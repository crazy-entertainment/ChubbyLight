#pragma once

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace chubby {
  // The first observer of a desktop switch queues one reset on the input thread.
  // Even a switch shorter than one monitor poll must release held buttons and keys.
  class InputGate {
    enum class State { stopped, active, resetting, paused, failed };
    using Clock = std::chrono::steady_clock;
    Clock::time_point nextRetry{};
    std::atomic<State> state{State::stopped};

  public:
    void start() { state = State::active; }

    bool accept(bool available, auto reset) {
      if (available) return state == State::active;
      auto expected = State::active;
      if (state.compare_exchange_strong(expected, State::resetting)) reset();
      return false;
    }

    // Only the monitor checks both the desktop and output before reopening.
    void poll(bool available, auto reset, Clock::time_point now) {
      if (!available) {
        accept(false, reset);
      } else if (state == State::paused) {
        state = State::active;
      } else if (state == State::failed && now >= nextRetry) {
        state = State::resetting;
        nextRetry = now + std::chrono::seconds(1);
        reset();
      }
    }

    void failed() { state = State::failed; }
    void cleared() { state = State::paused; }
  };

  // Private, inherited channel from the local Hive authority. Each message
  // replaces the whole allow-list. Never accept these messages from a peer.
  class StreamAdmission {
    std::vector<std::string> allowed, outside;
    std::uint64_t issued = 0;
    bool waiting = false;

  public:
    static constexpr std::size_t max_bytes = 20 * 1024;
    static constexpr std::uint64_t lifetime_ms = 3000;

    void finish(std::uint64_t now) {
      *this = {};
      issued = now;
    }

    bool replace(std::string_view line, std::uint64_t now) {
      allowed.clear();
      waiting = line.starts_with("CLW ");
      if (line.size() > max_bytes || (!waiting && !line.starts_with("CL1 "))) return false;
      line.remove_prefix(4);
      const auto time = std::from_chars(line.data(), line.data() + line.size(), issued);
      if (time.ec != std::errc{} || issued > now) return false;
      line.remove_prefix(time.ptr - line.data());

      std::vector<std::string> next;
      while (!line.empty()) {
        if (line.size() < 65 || line.front() != ' ') return false;
        auto id = line.substr(1, 64);
        if (id.find_first_not_of("0123456789ABCDEF") != id.npos) return false;
        next.emplace_back(id);
        line.remove_prefix(65);
      }
      // A new viewer sees the pointer until it reports otherwise. Drop the
      // old session's state even when the capture process stays warm.
      std::erase_if(outside, [&](const auto &id) { return std::ranges::find(next, id) == next.end(); });
      allowed.swap(next);
      return true;
    }

    void pointer_inside(const std::string &id, bool inside, std::uint64_t now) {
      if (!permits(id, now)) return;
      if (inside) std::erase(outside, id);
      else if (std::ranges::find(outside, id) == outside.end()) outside.push_back(id);
    }

    // One capture per output. Never remove another viewer's pointer.
    bool show_pointer() const { return allowed.empty() || outside.size() < allowed.size(); }

    bool paused() const { return waiting; }
    bool empty() const { return allowed.empty(); }

    // Without word from the service nobody is admitted.
    bool current(std::uint64_t now) const { return now >= issued && now - issued < lifetime_ms; }
    bool permits(std::string_view id, std::uint64_t now) const {
      return current(now) && std::ranges::find(allowed, id) != allowed.end();
    }
  };
}
