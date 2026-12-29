#pragma once

#include <openssl/evp.h>
#include <openssl/x509.h>
#include <memory>
#include <string>
#include <string_view>

namespace chubby {
  using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
  using Certificate = std::unique_ptr<X509, decltype(&X509_free)>;

  std::string hex(std::string_view data);
  std::string digest(std::string_view data);
  // How every key and certificate is named: its SHA-256 in capitals.
  inline bool valid_id(std::string_view id) { return id.size() == 64 && id.find_first_not_of("0123456789ABCDEF") == id.npos; }
  std::string random_secret();
  std::string random_digits(size_t count);
  // Whether a name from someone else can be shown as it is.
  bool presentable(const std::string &name);
  Key generate_key();
  Key read_key(std::string_view pem);
  std::string private_pem(EVP_PKEY *key);
  std::string public_pem(EVP_PKEY *key);
  std::string device_id(EVP_PKEY *key);
  Certificate certificate(EVP_PKEY *key);
  std::string sign(EVP_PKEY *key, std::string_view bytes);
  bool verify(EVP_PKEY *key, std::string_view bytes, std::string_view signature);
  Key read_public(std::string_view pem);
}
