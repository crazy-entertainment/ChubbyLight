#include "session_policy.h"
#include <barrier>
#include <cstdio>
#include <stdexcept>
#include <thread>

using namespace chubby;
using namespace std::chrono_literals;
using enum SessionResult;

#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed: " #test); } while (0)

namespace {
  auto time_now = std::chrono::steady_clock::time_point{};
  auto now() { return time_now; }
  const SessionRequest first{std::string(64, 'A'), std::string(64, '1'), "open"};
  const SessionRequest next{first.peer, std::string(64, '2'), "open"};
  const SessionRequest other{std::string(64, 'B'), first.certificate, "open"};
  const SessionRequest wrong_op{first.peer, first.certificate, "renew"};

  void rejected(auto fn) {
    try { fn(); }
    catch (const std::invalid_argument &) { return; }
    throw std::runtime_error("Invalid setting accepted");
  }

  void rules() {
    SessionPolicy host(now), second_host(now);
    CHECK(host.check(first) == allowed);
    CHECK(host.check({"forged", first.certificate, "open"}) == denied);
    CHECK(host.check({first.peer, std::string(64, 'g'), "open"}) == denied);
    for (auto op : {"join", "files", "agents", "renew", "close", ""})
      CHECK(host.check({first.peer, first.certificate, op}) == denied);
    host.set_peer_rule(first.peer, SessionRule::ask);
    host.set_peer_rule(other.peer, SessionRule::block);
    CHECK(host.check(first) == pending && host.check(other) == denied);
    CHECK(second_host.check(first) == allowed && second_host.check(other) == allowed);
    CHECK(host.approve(first));
    host.set_rule(SessionRule::block);
    CHECK(host.check(first) == allowed);
    host.clear_peer_rule(first.peer);
    CHECK(host.check(first) == denied);
    host.set_rule(SessionRule::instant);
    CHECK(host.check(first) == allowed && host.check(other) == denied);
    rejected([&] { host.set_peer_rule("", SessionRule::instant); });
    rejected([&] { host.set_peer_rule(other.peer, static_cast<SessionRule>(99)); });
    CHECK(host.check(other) == denied);
    host.clear_peer_rule(other.peer);
    CHECK(host.check(other) == allowed);
    std::puts("PASS independent hosts, overrides, membership and stream-only scope");
  }

  void approval() {
    SessionPolicy host(now);
    host.set_rule(SessionRule::ask);
    CHECK(!host.approve(first) && host.check(first) == pending);
    CHECK(!host.approve(other) && !host.approve(next) && !host.approve(wrong_op));
    CHECK(!host.cancel(next) && !host.issue_pin(first));
    CHECK(host.approve(first));
    CHECK(host.check(first, "unused") == denied && host.check(wrong_op) == denied);
    CHECK(host.check(next) == denied && host.check(other) == pending);
    CHECK(host.check(first) == allowed && host.check(first) == denied);
    CHECK(host.check(next) == pending && host.cancel(next));
    CHECK(!host.approve(next) && host.check(next) == denied);
    CHECK(host.approve(other));
    time_now += 2min;
    CHECK(!host.approve(other) && host.check(other) == pending);
    CHECK(host.approve(other));
    host.revoke(other.peer);
    CHECK(host.check(other) == pending && host.approve(other));
    host.set_rule(SessionRule::block);
    host.set_rule(SessionRule::ask);
    CHECK(host.check(other) == pending);
    std::puts("PASS approval is consumed once, cancelled, expired or revoked on access change");
  }

  void enrollment() {
    SessionPolicy host(now, SessionPolicy::Purpose::enrollment);
    host.set_rule(SessionRule::ask);
    auto a = first, b = next;
    a.operation = b.operation = "join";
    CHECK(host.check(first) == denied && host.check(a) == pending);
    CHECK(host.approve(a) && host.check(b) == pending && !host.approve(a));
    CHECK(host.cancel(b) && host.check(b) == denied);
    CHECK(host.check(a) == pending && host.approve(a) && host.check(a) == allowed);
    std::puts("PASS new enrollment request after restart needs fresh approval");
  }

  void pins() {
    SessionPolicy host(now);
    host.set_rule(SessionRule::pin);
    CHECK(!host.issue_pin(first) && host.check(first) == pending);
    CHECK(!host.approve(first) && !host.issue_pin(wrong_op) && !host.issue_pin(next));
    const auto code = host.issue_pin(first).value();
    CHECK(code.size() == 8 && code.find_first_not_of("0123456789") == code.npos);
    CHECK(!host.issue_pin(first));
    CHECK(host.prompts().size() == 1 && host.prompts().front().pin == code);
    CHECK(host.check(other, code) == denied && host.check(next, code) == denied);
    CHECK(host.check(wrong_op, code) == denied);
    std::barrier start(2);
    SessionResult a = pending;
    std::jthread thread([&] { start.arrive_and_wait(); a = host.check(first, code); });
    start.arrive_and_wait();
    auto b = host.check(first, code);
    thread.join();
    CHECK((a == allowed && b == denied) || (a == denied && b == allowed));
    CHECK(host.prompts().empty());
    CHECK(host.check(first) == denied && host.check(next) == pending);
    const auto fresh = host.issue_pin(next).value();
    for (int i = 0; i < 5; ++i) CHECK(host.check(next, "xxxxxxxx") == denied);
    CHECK(host.check(next, fresh) == retry_later && host.check(first) == denied);
    time_now += 2min;
    CHECK(host.check(next, fresh) == denied);
    CHECK(host.check(first) == pending);
    auto cancelled = host.issue_pin(first).value();
    CHECK(host.cancel(first) && host.check(first, cancelled) == denied);
    CHECK(host.check(next) == pending);
    auto before_reset = host.issue_pin(next).value();
    host.reset();
    CHECK(host.check(next, before_reset) == denied);
    std::puts("PASS fresh PIN, one simultaneous winner, attempt limit, expiry, cancellation and reset");
  }

  void passwords() {
    SessionPolicy host(now);
    // Fixed .NET reference vector, using mock UTF-8 text and salt bytes 0 through 15.
    const std::string text = "test \U0001f680";
    const std::string hash = "v1.AAECAwQFBgcICQoLDA0ODw==.mQ13wZEmrbO6oGk3Scj11O9VhQqOeenVeiDTszt1GnU=";
    host.set_rule(SessionRule::password, hash);
    rejected([&] { host.set_rule(SessionRule::password, hash.substr(1)); });
    rejected([&] { host.set_rule(SessionRule::password, hash.substr(0, 71) + "?"); });
    rejected([&] { SessionPolicy::hash_password(""); });
    rejected([&] { SessionPolicy::hash_password(std::string(1023, 'a') + "\U0001f680"); });
    rejected([&] { SessionPolicy::hash_password("\xed\xa0\x80"); });
    CHECK(host.check(first) == pending);
    CHECK(host.check(first, text) == allowed);
    for (int i = 0; i < 5; ++i) CHECK(host.check(first, "incorrect") == denied);
    time_now += 59s;
    CHECK(host.check(other, text) == retry_later);
    time_now += 1s;
    CHECK(host.check(other, text) == allowed);
    const auto local_hash = SessionPolicy::hash_password(text);
    CHECK(local_hash.size() == 72 && local_hash != SessionPolicy::hash_password(text));
    host.set_peer_rule(first.peer, SessionRule::password, local_hash);
    CHECK(host.check(first, text) == allowed);
    std::puts("PASS reference password, unique salts, invalid input and host-wide retry window");
  }

  void limit() {
    SessionPolicy host(now);
    host.set_rule(SessionRule::ask);
    for (int i = 0; i < 128; ++i)
      CHECK(host.check({std::string(61, '0') + std::to_string(100 + i), first.certificate, "open"}) == pending);
    CHECK(host.check(first) == retry_later);
    time_now += 2min;
    CHECK(host.check(first) == pending);
    std::puts("PASS bounded requests reclaim expired slots");
  }
}

int main() try {
  rules();
  approval();
  enrollment();
  pins();
  passwords();
  limit();
  return 0;
} catch (const std::exception &e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
