#include "management.h"
#include "identity.h"
#include "session_policy.h"
#include <openssl/asn1.h>
#include <openssl/err.h>
#include <openssl/pkcs12.h>
#include <stdexcept>

namespace chubby {
  namespace {
    using Json = nlohmann::json;
    using Locked = std::unique_ptr<X509_SIG, decltype(&X509_SIG_free)>;
    using Clear = std::unique_ptr<PKCS8_PRIV_KEY_INFO, decltype(&PKCS8_PRIV_KEY_INFO_free)>;
    constexpr int iterations = 600000;

    void check(bool valid) {
      if (!valid) throw std::invalid_argument("Invalid management policy or authorization");
    }

    std::string encode(const X509_SIG *key) {
      int count = i2d_X509_SIG(key, nullptr);
      check(count > 0 && count <= 512);
      unsigned char der[512], *cursor = der;
      check(i2d_X509_SIG(key, &cursor) == count);
      std::string result(4 * ((count + 2) / 3), '\0');
      EVP_EncodeBlock(reinterpret_cast<unsigned char *>(result.data()), der, count);
      return result;
    }

    Locked decode(const std::string &encoded) {
      check(!encoded.empty() && encoded.size() <= 684 && encoded.size() % 4 == 0);
      unsigned char der[513];
      int n = EVP_DecodeBlock(der, reinterpret_cast<const unsigned char *>(encoded.data()), static_cast<int>(encoded.size()));
      check(n > 0);
      const unsigned char *cursor = der;
      Locked key(d2i_X509_SIG(nullptr, &cursor, n), X509_SIG_free);
      check(key && encode(key.get()) == encoded);
      // Only accept our PKCS#8 profile before asking OpenSSL to run a network-supplied KDF.
      const X509_ALGOR *alg;
      const ASN1_OCTET_STRING *ciphertext;
      X509_SIG_get0(key.get(), &alg, &ciphertext);
      check(OBJ_obj2nid(alg->algorithm) == NID_pbes2 && alg->parameter &&
            ASN1_STRING_length(ciphertext) > 0 && ASN1_STRING_length(ciphertext) % 16 == 0);
      std::unique_ptr<PBE2PARAM, decltype(&PBE2PARAM_free)> pbe(
        static_cast<PBE2PARAM *>(ASN1_TYPE_unpack_sequence(ASN1_ITEM_rptr(PBE2PARAM), alg->parameter)), PBE2PARAM_free);
      check(pbe && OBJ_obj2nid(pbe->keyfunc->algorithm) == NID_id_pbkdf2 &&
            pbe->keyfunc->parameter && pbe->encryption->parameter);
      std::unique_ptr<PBKDF2PARAM, decltype(&PBKDF2PARAM_free)> kdf(
        static_cast<PBKDF2PARAM *>(ASN1_TYPE_unpack_sequence(ASN1_ITEM_rptr(PBKDF2PARAM), pbe->keyfunc->parameter)),
        PBKDF2PARAM_free);
      auto block = [](const ASN1_TYPE *value) {
        return value->type == V_ASN1_OCTET_STRING && ASN1_STRING_length(value->value.octet_string) == 16;
      };
      check(kdf && block(kdf->salt) && ASN1_INTEGER_get(kdf->iter) == iterations && !kdf->keylength &&
            kdf->prf && OBJ_obj2nid(kdf->prf->algorithm) == NID_hmacWithSHA256 &&
            (!kdf->prf->parameter || kdf->prf->parameter->type == V_ASN1_NULL) &&
            OBJ_obj2nid(pbe->encryption->algorithm) == NID_aes_256_cbc && block(pbe->encryption->parameter));
      return key;
    }
  }

  Management Management::create(std::string_view mode, const std::set<std::string> &admins, std::string_view password) {
    Json data = Management{}.json();
    data["mode"] = mode;
    data["admins"] = admins;
    if (!password.empty()) {
      check(valid_password(password));
      int length = static_cast<int>(password.size());
      auto key = generate_key();
      Clear clear(EVP_PKEY2PKCS8(key.get()), PKCS8_PRIV_KEY_INFO_free);
      check(bool(clear));
      Locked locked(PKCS8_encrypt(-1, EVP_aes_256_cbc(), password.data(), length, nullptr, 16, iterations,
                                  clear.get()), X509_SIG_free);
      check(bool(locked));
      data["publicKey"] = public_pem(key.get());
      data["lockedKey"] = encode(locked.get());
    }
    return read(data);
  }

  Management Management::read(const Json &data) {
    check(data.is_object() && data.size() == 4);
    const auto &mode = data.at("mode"), &admins = data.at("admins");
    check((mode == "open" || mode == "protected" || mode == "restricted") &&
          admins.is_array() && admins.size() <= 256 && (mode == "restricted") == !admins.empty());
    std::string_view previous;
    for (const auto &entry : admins) {
      const auto &id = entry.get_ref<const std::string &>();
      check(valid_id(id) && id > previous);
      previous = id;
    }
    const auto &pub = data.at("publicKey").get_ref<const std::string &>();
    const auto &locked = data.at("lockedKey").get_ref<const std::string &>();
    check(pub.empty() == locked.empty() && (mode != "open" || pub.empty()) &&
          (mode != "protected" || !pub.empty()));
    if (!pub.empty()) {
      read_public(pub);
      decode(locked);
    }
    Management result;
    result.rules = data;
    return result;
  }

  bool Management::allows(std::string_view author) const {
    if (!valid_id(author)) return false;
    if (rules.at("mode") != "restricted") return true;
    for (const auto &admin : rules.at("admins"))
      if (admin.get_ref<const std::string &>() == author) return true;
    return false;
  }

  std::string Management::message(std::string_view author, std::string_view payload) const {
    return "ChubbyLight/management/1\n" + digest(rules.dump()) + "\n" + std::string(author) + "\n" + std::string(payload);
  }

  std::string Management::prove(std::string_view author, std::string_view payload, std::string_view password) const {
    check(allows(author) && !payload.empty());
    const auto &locked = rules.at("lockedKey").get_ref<const std::string &>();
    if (locked.empty()) {
      check(password.empty());
      return {};
    }
    auto encrypted = decode(locked);
    check(valid_password(password));
    Clear clear(PKCS8_decrypt(encrypted.get(), password.data(), static_cast<int>(password.size())), PKCS8_PRIV_KEY_INFO_free);
    if (!clear) ERR_clear_error();
    check(bool(clear));
    Key key(EVP_PKCS82PKEY(clear.get()), EVP_PKEY_free);
    check(key && public_pem(key.get()) == rules.at("publicKey").get_ref<const std::string &>());
    return sign(key.get(), message(author, payload));
  }

  bool Management::verify(std::string_view author, std::string_view payload, std::string_view proof) const {
    if (!allows(author) || payload.empty()) return false;
    const auto &pub = rules.at("publicKey").get_ref<const std::string &>();
    if (pub.empty()) return proof.empty();
    return chubby::verify(read_public(pub).get(), message(author, payload), proof);
  }
}
