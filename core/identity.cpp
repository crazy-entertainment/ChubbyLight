#include "identity.h"
#include <openssl/crypto.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <span>
#include <stdexcept>

namespace chubby {
  namespace {
    // OpenSSL would load a settings file, and any library it names, from the folder of the PC that built it.
    // Every program on this PC may create that folder, but this code can run with the rights of Windows.
    [[maybe_unused]] const int isolated = OPENSSL_init_crypto(OPENSSL_INIT_NO_LOAD_CONFIG, nullptr);

    using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;
    using Context = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

    void check(bool ok) {
      if (!ok) throw std::runtime_error("Device credential unavailable");
    }

    std::string hex(std::span<const unsigned char> data) {
      return chubby::hex({reinterpret_cast<const char *>(data.data()), data.size()});
    }

    std::string contents(BIO *bio) {
      char *data = nullptr;
      auto size = BIO_get_mem_data(bio, &data);
      check(data && size > 0);
      return {data, static_cast<size_t>(size)};
    }

    void check_key(EVP_PKEY *key) {
      char group[64]{};
      check(key && EVP_PKEY_is_a(key, "EC") && EVP_PKEY_get_group_name(key, group, sizeof(group), nullptr) == 1 &&
            OBJ_txt2nid(group) == NID_X9_62_prime256v1);
    }
  }

  std::string hex(std::string_view data) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(data.size() * 2);
    for (const unsigned char byte : data) {
      result += digits[byte >> 4];
      result += digits[byte & 15];
    }
    return result;
  }

  std::string digest(std::string_view data) {
    std::array<unsigned char, 32> out;
    check(EVP_Digest(data.data(), data.size(), out.data(), nullptr, EVP_sha256(), nullptr) == 1);
    return hex(out);
  }

  std::string random_digits(size_t count) {
    std::string digits;
    while (digits.size() < count) {
      unsigned char byte;
      check(RAND_priv_bytes(&byte, 1) == 1);
      if (byte < 250) digits += static_cast<char>('0' + byte % 10);
    }
    return digits;
  }

  bool presentable(const std::string &name) {
    return !name.empty() && name.size() <= 128 && std::ranges::none_of(name, [](unsigned char c) { return c < 32 || c == '<' || c == '>'; });
  }

  std::string random_secret() {
    std::array<unsigned char, 32> bytes;
    check(RAND_priv_bytes(bytes.data(), static_cast<int>(bytes.size())) == 1);
    return hex(bytes);
  }

  Key generate_key() {
    Key key(EVP_EC_gen("prime256v1"), EVP_PKEY_free);
    check(key != nullptr);
    return key;
  }

  Key read_key(std::string_view pem) {
    check(!pem.empty() && pem.size() <= 4096);
    Bio bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), BIO_free);
    check(bio != nullptr);
    Key key(PEM_read_bio_PrivateKey(bio.get(), nullptr, [](char *, int, int, void *) { return -1; }, nullptr), EVP_PKEY_free);
    check_key(key.get());
    return key;
  }

  Key read_public(std::string_view pem) {
    check(!pem.empty() && pem.size() <= 512);
    Bio bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), BIO_free);
    check(bio != nullptr);
    Key key(PEM_read_bio_PUBKEY(bio.get(), nullptr, nullptr, nullptr), EVP_PKEY_free);
    check_key(key.get());
    check(public_pem(key.get()) == pem);
    return key;
  }

  std::string private_pem(EVP_PKEY *key) {
    Bio bio(BIO_new(BIO_s_mem()), BIO_free);
    check(bio && PEM_write_bio_PrivateKey(bio.get(), key, nullptr, nullptr, 0, nullptr, nullptr) == 1);
    return contents(bio.get());
  }

  std::string public_pem(EVP_PKEY *key) {
    Bio bio(BIO_new(BIO_s_mem()), BIO_free);
    check(bio && PEM_write_bio_PUBKEY(bio.get(), key) == 1);
    return contents(bio.get());
  }

  std::string device_id(EVP_PKEY *key) {
    // Pin the public key so renewing the TLS certificate preserves local rules.
    check_key(key);
    unsigned char *buffer = nullptr;
    int size = i2d_PUBKEY(key, &buffer);
    check(size > 0 && buffer);
    const auto release = [](unsigned char *p) { OPENSSL_free(p); };
    std::unique_ptr<unsigned char, decltype(release)> der(buffer, release);
    return digest({reinterpret_cast<const char *>(der.get()), static_cast<size_t>(size)});
  }

  Certificate certificate(EVP_PKEY *key) {
    Certificate result(X509_new(), X509_free);
    auto cert = result.get();
    uint64_t serial{};
    check(cert && RAND_bytes(reinterpret_cast<unsigned char *>(&serial), sizeof(serial)) == 1);
    check(X509_set_version(cert, 2) && ASN1_INTEGER_set_uint64(X509_get_serialNumber(cert), serial | 1) &&
          X509_gmtime_adj(X509_getm_notBefore(cert), -300) &&
          X509_gmtime_adj(X509_getm_notAfter(cert), 365L * 86400) && X509_set_pubkey(cert, key));
    // From version 4 on OpenSSL doesn't let the name inside a certificate be changed.
    const std::unique_ptr<X509_NAME, decltype(&X509_NAME_free)> name(X509_NAME_new(), X509_NAME_free);
    check(name && X509_NAME_add_entry_by_txt(name.get(), "CN", MBSTRING_ASC,
          reinterpret_cast<const unsigned char *>("ChubbyLight"), -1, -1, 0) == 1 &&
          X509_set_subject_name(cert, name.get()) && X509_set_issuer_name(cert, name.get()) && X509_sign(cert, key, EVP_sha256()) > 0);
    return result;
  }

  std::string sign(EVP_PKEY *key, std::string_view bytes) {
    Context context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    std::array<unsigned char, 80> signature;
    size_t size = signature.size();
    check(context && EVP_DigestSignInit(context.get(), nullptr, EVP_sha256(), nullptr, key) == 1 &&
          EVP_DigestSign(context.get(), signature.data(), &size,
            reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size()) == 1);
    return hex(std::span(signature).first(size));
  }

  bool verify(EVP_PKEY *key, std::string_view bytes, std::string_view signature) {
    if (signature.empty() || signature.size() > 160 || signature.size() % 2 ||
        signature.find_first_not_of("0123456789ABCDEF") != signature.npos) return false;
    std::array<unsigned char, 80> raw;
    size_t size = 0;
    std::string text(signature);
    if (!OPENSSL_hexstr2buf_ex(raw.data(), raw.size(), &size, text.c_str(), '\0')) return false;
    Context context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return context && EVP_DigestVerifyInit(context.get(), nullptr, EVP_sha256(), nullptr, key) == 1 &&
        EVP_DigestVerify(context.get(), raw.data(), size,
          reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size()) == 1;
  }
}
