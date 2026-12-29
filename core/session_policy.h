#pragma once
#include <array>
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chubby {
  enum class SessionRule { instant, ask, pin, password, block };
  SessionRule access_mode(std::string_view mode);
  bool valid_password(std::string_view text);
  enum class SessionResult { allowed, denied, pending, retry_later };

  struct SessionRequest {
    std::string peer, certificate, operation, name;
  };

  // Enrollment and streaming use separate gates. Callers check the invitation
  // or current membership and rights on every authenticated poll.
  class SessionPolicy {
    using Time = std::chrono::steady_clock::time_point;

  public:
    enum class Purpose { stream, enrollment };
    explicit SessionPolicy(Time (&now)() = std::chrono::steady_clock::now, Purpose purpose = Purpose::stream)
      : clock(now), operation(purpose == Purpose::stream ? "open" : "join") {}
    static std::string hash_password(std::string_view password);
    void set_rule(SessionRule rule, std::string_view hash = {});
    void set_peer_rule(const std::string &peer, SessionRule rule, std::string_view hash = {});
    void clear_peer_rule(const std::string &peer);

    SessionResult check(const SessionRequest &request,
                        std::optional<std::string_view> credential = {});
    struct Prompt {
      std::string peer, certificate, pin, name;
    };
    std::vector<Prompt> prompts();
    bool approve(const SessionRequest &request);
    std::optional<std::string> issue_pin(const SessionRequest &request);
    bool cancel(const SessionRequest &request);
    void revoke(const std::string &peer);
    void reset();

  private:
    struct Rule {
      SessionRule mode = SessionRule::instant;
      std::array<unsigned char, 16> salt{};
      std::array<unsigned char, 32> hash{};
      bool operator==(const Rule &) const = default;
    };
    struct Pending {
      std::string certificate;
      Time started;
      std::string name;
      std::array<char, 8> pin{};
      unsigned attempts = 0;
      bool approved = false, closed = false;
      void close();
      ~Pending() { close(); }
    };

    Time (&clock)();
    const std::string_view operation;
    std::mutex mutex;
    Rule fallback;
    std::map<std::string, Rule> overrides;
    std::map<std::string, Pending> requests;
    Time window{};
    unsigned failures = 0;

    static Rule parse_rule(SessionRule rule, std::string_view hash);
    const Rule &rule_for(const std::string &peer) const;
    Pending *find_pending(const SessionRequest &request);
  };
}
