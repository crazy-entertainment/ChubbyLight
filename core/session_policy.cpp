#include "session_policy.h"
#include "identity.h"
#include <openssl/asn1.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <algorithm>
#include <span>
#include <stdexcept>

namespace chubby {
  using namespace std::chrono_literals;
  namespace {
    constexpr auto lifetime = 2min;
    constexpr unsigned max_attempts = 5;

    bool valid(const SessionRequest &request, std::string_view operation) {
      return request.operation == operation && valid_id(request.peer) && valid_id(request.certificate);
    }

    struct Derived {
      std::array<unsigned char, 32> bytes{};
      Derived(std::string_view password, const std::array<unsigned char, 16> &salt) {
        if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt.data(),
              static_cast<int>(salt.size()), 600000, EVP_sha256(), static_cast<int>(bytes.size()), bytes.data()) != 1)
          throw std::runtime_error("Cannot verify session password");
      }
      ~Derived() { OPENSSL_cleanse(bytes.data(), bytes.size()); }
    };

    std::string encode(std::span<const unsigned char> bytes) {
      std::string result(4 * ((bytes.size() + 2) / 3), '\0');
      EVP_EncodeBlock(reinterpret_cast<unsigned char *>(result.data()), bytes.data(), static_cast<int>(bytes.size()));
      return result;
    }

    template<size_t N>
    bool decode(std::string_view text, std::array<unsigned char, N> &bytes) {
      // EVP_DecodeBlock emits up to two extra bytes for the '=' padding.
      std::array<unsigned char, N + 2> buffer{};
      if (text.size() != 4 * ((N + 2) / 3) ||
          EVP_DecodeBlock(buffer.data(), reinterpret_cast<const unsigned char *>(text.data()),
                          static_cast<int>(text.size())) < 0) return false;
      std::copy_n(buffer.begin(), N, bytes.begin());
      return encode(bytes) == text;
    }
  }

  // Match the reference's limit in UTF-16 code units, but hash strict UTF-8.
  bool valid_password(std::string_view password) {
    if (password.empty() || password.size() > 3072) return false;
    unsigned units = 0;
    while (!password.empty()) {
      unsigned long value;
      int bytes = UTF8_getc(reinterpret_cast<const unsigned char *>(password.data()),
                            static_cast<int>(password.size()), &value);
      if (bytes <= 0 || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
      units += value > 0xffff ? 2 : 1;
      password.remove_prefix(bytes);
    }
    return units <= 1024;
  }

  SessionRule access_mode(std::string_view mode) {
    if (mode == "instant") return SessionRule::instant;
    if (mode == "ask") return SessionRule::ask;
    if (mode == "pin") return SessionRule::pin;
    if (mode == "password") return SessionRule::password;
    if (mode == "block") return SessionRule::block;
    throw std::invalid_argument("Invalid access rule");
  }

  std::string SessionPolicy::hash_password(std::string_view password) {
    if (!valid_password(password)) throw std::invalid_argument("Invalid session password");
    std::array<unsigned char, 16> salt;
    if (RAND_priv_bytes(salt.data(), static_cast<int>(salt.size())) != 1)
      throw std::runtime_error("Cannot generate session salt");
    return "v1." + encode(salt) + "." + encode(Derived(password, salt).bytes);
  }

  SessionPolicy::Rule SessionPolicy::parse_rule(SessionRule rule, std::string_view hash) {
    Rule result{rule};
    if (rule == SessionRule::password) {
      if (hash.size() == 72 && hash.starts_with("v1.") && hash[27] == '.' &&
          decode(hash.substr(3, 24), result.salt) && decode(hash.substr(28), result.hash)) return result;
    } else if (hash.empty() && (rule == SessionRule::instant || rule == SessionRule::ask ||
                               rule == SessionRule::pin || rule == SessionRule::block)) return result;
    throw std::invalid_argument("Invalid session rule");
  }

  const SessionPolicy::Rule &SessionPolicy::rule_for(const std::string &peer) const {
    auto it = overrides.find(peer);
    return it == overrides.end() ? fallback : it->second;
  }

  void SessionPolicy::set_rule(SessionRule rule, std::string_view hash) {
    auto next = parse_rule(rule, hash);
    std::lock_guard lock(mutex);
    if (fallback == next) return;
    fallback = next;
    std::erase_if(requests, [&](const auto &entry) { return !overrides.contains(entry.first); });
  }

  void SessionPolicy::set_peer_rule(const std::string &peer, SessionRule rule, std::string_view hash) {
    if (!valid_id(peer)) throw std::invalid_argument("Invalid device ID");
    auto next = parse_rule(rule, hash);
    std::lock_guard lock(mutex);
    if (rule_for(peer) != next) requests.erase(peer);
    overrides[peer] = next;
  }

  void SessionPolicy::clear_peer_rule(const std::string &peer) {
    std::lock_guard lock(mutex);
    if (overrides.erase(peer)) requests.erase(peer);
  }

  void SessionPolicy::Pending::close() {
    OPENSSL_cleanse(pin.data(), pin.size());
    closed = true;
  }

  SessionResult SessionPolicy::check(const SessionRequest &request,
                                     std::optional<std::string_view> credential) {
    using enum SessionResult;
    if (!valid(request, operation)) return denied;
    std::lock_guard lock(mutex);
    const auto &peer = request.peer;
    const auto &rule = rule_for(peer);
    if (rule.mode == SessionRule::instant) return allowed;
    if (rule.mode == SessionRule::block) return denied;

    auto now = clock();
    if (rule.mode == SessionRule::password) {
      // A host-wide budget prevents retries through different device identities.
      if (failures && now - window >= 1min) failures = 0;
      if (failures >= max_attempts) return retry_later;
      if (!credential) return pending;
      if (valid_password(*credential) &&
          CRYPTO_memcmp(Derived(*credential, rule.salt).bytes.data(), rule.hash.data(), rule.hash.size()) == 0)
        return allowed;
      if (!failures) window = now;
      ++failures;
      return denied;
    }

    std::erase_if(requests, [&](const auto &entry) { return now - entry.second.started >= lifetime; });
    auto it = requests.find(peer);
    // A restarted applicant retains its authenticated key, but needs a fresh decision.
    if (it == requests.end() || ((it->second.closed || operation == "join") &&
                                it->second.certificate != request.certificate)) {
      if (credential) return denied;
      if (it == requests.end() && requests.size() >= 128) return retry_later;
      requests.insert_or_assign(peer, Pending{request.certificate, now, request.name});
      return pending;
    }
    auto &entry = it->second;
    if (entry.closed || entry.certificate != request.certificate) return denied;
    if (rule.mode == SessionRule::ask) {
      if (credential) return denied;
      if (!entry.approved) return pending;
    } else {
      if (entry.attempts >= max_attempts) return retry_later;
      if (!credential || !entry.pin.front()) return pending;
      ++entry.attempts;
      if (credential->size() != entry.pin.size() ||
          CRYPTO_memcmp(credential->data(), entry.pin.data(), entry.pin.size()) != 0) return denied;
    }
    entry.close();
    return allowed;
  }

  SessionPolicy::Pending *SessionPolicy::find_pending(const SessionRequest &request) {
    if (!valid(request, operation)) return nullptr;
    auto it = requests.find(request.peer);
    if (it == requests.end() || it->second.certificate != request.certificate ||
        it->second.closed || clock() - it->second.started >= lifetime) return nullptr;
    return &it->second;
  }

  std::vector<SessionPolicy::Prompt> SessionPolicy::prompts() {
    std::lock_guard lock(mutex);
    std::vector<Prompt> list;
    for (const auto &[peer, entry] : requests) {
      if (entry.approved || entry.closed || entry.attempts >= max_attempts || clock() - entry.started >= lifetime) continue;
      list.push_back({peer, entry.certificate,
                      entry.pin.front() ? std::string(entry.pin.data(), entry.pin.size()) : "", entry.name});
    }
    return list;
  }

  bool SessionPolicy::approve(const SessionRequest &request) {
    std::lock_guard lock(mutex);
    auto entry = find_pending(request);
    if (!entry || rule_for(request.peer).mode != SessionRule::ask) return false;
    entry->approved = true;
    return true;
  }

  std::optional<std::string> SessionPolicy::issue_pin(const SessionRequest &request) {
    std::lock_guard lock(mutex);
    auto entry = find_pending(request);
    if (!entry || rule_for(request.peer).mode != SessionRule::pin || entry->pin.front()) return {};
    const auto pin = random_digits(entry->pin.size());
    std::copy(pin.begin(), pin.end(), entry->pin.begin());
    return pin;
  }

  bool SessionPolicy::cancel(const SessionRequest &request) {
    std::lock_guard lock(mutex);
    auto entry = find_pending(request);
    if (!entry) return false;
    entry->close();
    return true;
  }

  void SessionPolicy::revoke(const std::string &peer) {
    std::lock_guard lock(mutex);
    requests.erase(peer);
  }

  void SessionPolicy::reset() {
    std::lock_guard lock(mutex);
    for (auto &[peer, entry] : requests) entry.close();
  }
}
