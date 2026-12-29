#pragma once
#include "device.h"
#include "features.h"
#include "preview.h"
#include "screens.h"
#include "worker.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <thread>

namespace chubby {
  // Shares this PC. It decides who may watch, which screens they get and when it ends, and runs the hosts for that.
  class DesktopHost {
  public:
    // Locked means Windows is locked but the installed service can still show and control it.
    enum class Desktop { ready, locked, waiting, disconnected };
    // Without the feature "Host" it shares nothing, whatever the rules say.
    DesktopHost(Device &device, const Features &features, std::string address, Desktop (*state)() = desktop_state);
    ~DesktopHost();
    Json handle(EVP_PKEY *peer, const Json &request);
    enum class End { stopped, inactive, lost };
    void disconnect(End reason = End::stopped);
    // Windows or ChubbyLight is closing. Whoever is watching learns why the picture ends.
    void farewell(bool leaving);
    // Whether this PC may tell us to close a stream it can see on our screen.
    bool watched_by(const std::string &peer);
    // Who watches, by ID, who of them last moved the mouse and whether that goes on, and the names of the real screens they see.
    std::wstring shared_screen(const std::string &peer, const std::string &certificate = {});
    Json audience();
    void local_activity(std::string_view events);
    Json activity(const std::string &viewer, const std::string &fingerprint, const std::string &here);
    void locked();
    void set_rule(const std::string &peer, const std::string &mode, std::string_view password);
    size_t viewers();
    // Whether someone at this PC would see a question.
    std::atomic_bool attended = true;
    // Applies a change of membership or rules to running streams without waiting for the next heartbeat.
    void check();
    // The feature a waiting request wants to use and whether the real screens stay on. Empty for a plain desktop.
    Json wanted_feature(const std::string &peer, const std::string &certificate);

  private:
    using Clock = std::chrono::steady_clock;
    // The answer to "which screens do I send?". Usually one monitor.
    struct Selection {
      std::vector<std::string> screens;  // IDs in the order of the pictures.
      std::string feature;               // It makes the last screens, one for each order.
      std::string shown;                 // The feature that shows more than one picture over there.
      Json orders = Json::array();
      size_t monitors() const { return screens.size() - orders.size(); }
      // The same wish. A feature's screens get new IDs each time.
      bool same(const Selection &other) const {
        return shown == other.shown && orders == other.orders && std::equal(screens.begin(), screens.begin() + monitors(),
                                                    other.screens.begin(), other.screens.begin() + other.monitors());
      }
    };
    struct Lease {
      std::string peer;
      Clock::time_point expires;
      uint64_t epoch;
      Selection selection;
      std::bitset<capture_slots> started{};
    };

    Device &device;
    const Features &features;
    const std::filesystem::path *const program;  // Of the host. Null on a PC that only watches others, or does neither.
    const std::string address;
    static Desktop desktop_state();
    Desktop (*const state)();
    // Someone at the PC can see and answer a prompt.
    bool interactive() const { return state() == Desktop::ready; }
    static bool visible(Desktop status) { return status == Desktop::ready || status == Desktop::locked; }

    Json offer(EVP_PKEY *peer, const Json &request, bool preview);
    static std::optional<Selection> read_selection(const Json &request, const std::string &fingerprint);
    Json session(EVP_PKEY *peer, const Json &request);

    void suspend(Desktop status);
    void collect_starts();
    void end_sessions(End reason);
    std::mutex mutex;
    std::condition_variable_any wake;
    // One host process per screen. As in Sunshine it stays ready, because its start and its test of the graphics
    // card take seconds. Only the heartbeat thread starts and ends them, and never while a session uses them.
    struct Engine {
      std::unique_ptr<Worker> worker;
      std::string config, certificate;
      LUID card{};
    };
    std::array<Engine, capture_slots> engines;
    Clock::time_point next_start{};
    struct Capture {
      struct Output {
        std::string id;
        CaptureTarget target;
        std::string title;
        Worker *engine = nullptr;
        std::string certificate;
        const char *encoder = nullptr, *next = nullptr;  // "GPU" or "CPU", once it is known, and the one that is about to take over.
        Clock::time_point announced{};
      };
      std::vector<Output> outputs;
      size_t slot(const std::string &id) const {
        return std::ranges::find(outputs, id, &Output::id) - outputs.begin();
      }
      // The program that made some of the screens. When it is told to stop, the previous ones come back.
      std::string feature;
      std::unique_ptr<Worker> maker;
    };
    struct MadeScreen { DisplayTarget target; std::string title; };
    void bind_output(unsigned slot, Capture::Output &output);
    void launch(unsigned slot, const CaptureTarget &target);
    bool await(unsigned slot, Clock::time_point deadline, const std::function<bool()> &cancelled);
    void keep_ready(std::stop_token stop);
    bool make_screens(Capture &capture, const Selection &selection, std::vector<MadeScreen> &made, const std::function<bool()> &cancelled);
    void settle(Capture &capture);
    std::unique_ptr<Capture> host;
    // Ending a stream can take seconds. The host is told at once, and the heartbeat thread waits for it.
    std::vector<std::unique_ptr<Capture>> closing;
    // The screens of this PC are about to change. What Windows says about them now won't last.
    bool changing = false;
    void retire(End reason = End::lost);

    uint64_t generation = 0;
    bool fresh = false;
    std::map<std::pair<std::string, PreviewSize>, Clock::time_point> preview_after;
    bool goodbye = false;
    // What the start of a session is busy with, for the PC that waits for it.
    std::string doing;
    Selection layout;
    std::map<std::string, Lease> leases, pending, interrupted;
    struct Activity {
      std::string peer;  // Empty for a physical device here.
      Clock::time_point when{};
      bool recent() const { return when != Clock::time_point{} && Clock::now() - when < std::chrono::seconds(2); }
    } mouse, keyboard;
    std::map<std::string, Lease> admitted;
    // Why a session that was already accepted could not start, for the PC that asked.
    struct Failure { std::string feature, reason; };
    std::map<std::string, std::pair<Lease, Failure>> failures;
    static Json unavailable(const Failure &failure);
    void give_up(const Failure &failure);
    void invalidate(const std::string &peer);
    std::jthread heartbeat;

    std::string configuration(unsigned slot) const;
    void start(uint64_t attempt, std::stop_token stop, const Selection &selection);
    std::vector<Screen> available_screens() const;
    bool made_slot(size_t slot) const { return slot >= layout.monitors() && slot < layout.screens.size(); }
    void extend(std::unique_lock<std::mutex> &lock, std::stop_token stop);
    void prune();
    void refresh();
  };
}
