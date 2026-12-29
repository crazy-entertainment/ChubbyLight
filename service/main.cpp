#include <list>
#include <winsock2.h>
#include "channels.h"
#include "desktop.h"
#include "network.h"
#include "preview.h"
#include "update.h"
#include "viewer.h"
#include <future>
#include "windows_service.h"
#include "windows_session.h"
#include "arguments.h"
#include "download.h"
#include "welcome.h"
#include <functional>
#include <utility>
#include <fstream>
#include <iostream>
#include <limits>

namespace chubby {
  using namespace std::chrono_literals;
  namespace fs = std::filesystem;
  constexpr uint16_t service_port = 49021;
  constexpr uint16_t discovery_port = 49022;
  constexpr uint16_t download_port = 49023;

  static fs::path program() {
    wchar_t path[32768];
    auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    require(length && length < std::size(path));
    return path;
  }

  static fs::path runtime() { return program().parent_path(); }

  static std::string local_name() {
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = std::size(name);
    if (!GetComputerNameW(name, &size)) return "PC";
    char text[sizeof(name) * 2];
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, size, text, sizeof(text), nullptr, nullptr);
    return bytes > 0 ? std::string(text, bytes) : "PC";
  }

  static Json read_invitation(const fs::path &file) {
    auto size = fs::file_size(file);
    require(size && size <= 1024 * 1024);
    std::string data(static_cast<size_t>(size), '\0');
    std::ifstream in(file, std::ios::binary);
    require(bool(in.read(data.data(), static_cast<std::streamsize>(size))));
    return parse_record(data);
  }

  // What an invitation would do on this PC.
  static std::string purpose(const Device *node, const Json &file) {
    const auto invitation = Invitation::read(file, release);
    return node ? node->purpose(invitation) : "join " + invitation.root;
  }

  // Which version and features this PC has now.
  static void settle_in(Device &node, const Features &features) {
    if (features.version().list.empty()) return;
    node.keep_only(features.chosen());
    node.runs(features.version());
  }

  class Station {
    using Clock = std::chrono::steady_clock;
    struct Computer {
      Endpoint endpoint;
      std::string name;
      std::set<std::string> heads;
      Clock::time_point seen;
      bool recent(Clock::time_point now = Clock::now()) const { return now - seen < Device::sync_lifetime; }
      Json screens;
      bool sharing, can_preview, changing, blurred;
      Json screen_maker; // Older PCs don't advertise this capability.
      std::string watching;  // The PC whose stream it has in front.
      Json version;          // Of ChubbyLight. Null if it is too old to say.
    };
    // Where another PC of the Hive has seen one. A search ends at a hotspot, but the PC that offers it sees both sides.
    struct Told {
      Endpoint endpoint;
      Clock::time_point until, next;
      std::string by;       // The name of the PC that sees it,
      bool failed = false;  // and whether this one has tried in vain to reach it there.
    };

    Device &node;
    const Features &features;
    Channels &channels;
    Welcome &welcome;
    bool enrollment_only;
    DesktopHost host;
    std::optional<Transport> network;
    std::mutex mutex;
    std::map<std::string, Computer> computers;
    std::map<std::string, Told> hearsay;
    std::map<std::string, Clock::time_point> outside_next;  // When to look for a PC through Tailscale again.
    std::map<std::string, Clock::time_point> waking;        // Sleeping PCs that someone here wants, and until when.
    struct Playback {
      std::string session = random_secret();
      std::string peer, name;
      std::string step;  // What an opening stream is waiting for right now.
      std::vector<DWORD> processes;
      // Gone means that the picture is closed. The other PC may still have to hear about it before the thread has finished.
      bool closing = false, gone = false, finished = false;
      bool nested = true;  // Whether the other PC has a stream open itself. It says so every second. Until then it may.
      std::jthread thread;
    };
    std::map<uint64_t, Playback> viewers;
    uint64_t last_view = 0, current = 0;
    std::string failure, failed_peer, failed_session;
    std::function<void()> changed;
    std::string challenge, attempt, credential;
    std::string sponsor, sponsor_name, nonce = random_secret();
    Clock::time_point join_deadline{};
    Endpoint sponsor_endpoint;
    std::optional<std::pair<Endpoint,Json>> withdrawal;
    bool join_stopped = false;
    bool rejected = false;
    const Clock::time_point started = Clock::now();
    std::jthread discovery;
    std::mutex companions;  // One after another, so the last word is the newest.
    std::list<std::shared_future<bool>> questions;
    struct Outgoing {
      std::atomic_bool finished = false;
      std::jthread thread;
    };
    std::list<Outgoing> outgoing;
    std::atomic<Clock::time_point> pressed{Clock::time_point{}};
    std::mutex updating;
    LocalHandle installer;  // It stops this service as soon as the new version is unpacked.
    bool installs() const { return installer && WaitForSingleObject(installer.get(), 0) == WAIT_TIMEOUT; }

    // The local pipe stays responsive while one authenticated request is in
    // flight. The future joins before the transport is destroyed.
    struct Preview {
      std::string id;
      PreviewSize size;
      Json screens;
      uint64_t epoch;
      Clock::time_point expires;
      std::future<Json> images;
      bool blurred = false;
    };
    // The large picture for an opening stream doesn't wait for the others.
    std::optional<Preview> preview, opening;

    void request_preview(const std::string &id, bool all, const std::string &screen) {
      std::lock_guard lock(mutex);
      auto &slot = screen.empty() ? preview : opening;
      if (slot) return;
      const auto size = !screen.empty() ? PreviewSize::opening : all ? PreviewSize::monitors : PreviewSize::tile;
      const auto pc = computers.find(id);
      const auto epoch = node.stream_epoch(id);
      slot.emplace(Preview{id, size, Json::array(), epoch, Clock::now() + 6s, {}});
      if (!network || !epoch || pc == computers.end() || !pc->second.can_preview ||
          pc->second.screens.empty() || !pc->second.recent()) return;
      slot->screens = pc->second.screens;
      slot->blurred = pc->second.blurred;
      slot->images = std::async(std::launch::async, [this,peer=pc->second.endpoint,size,screen,screens=slot->screens,blurred=slot->blurred] {
        try {
          Json wanted = {{"op","preview"},{"all",size == PreviewSize::monitors}};
          if (!screen.empty()) wanted["screen"] = screen;
          auto reply = network->request(peer, peer.id, wanted);
          if (reply.at("ok") == true) return preview_images(reply, screen.empty() ? screens : Json::array({Json{{"id",screen}}}), size, blurred);
        } catch (const std::exception &) { /* A missing preview leaves the artwork in place. */ }
        return Json::object();
      });
    }

    void take_preview(Json &status, std::optional<Preview> &slot, const char *name) {
      if (!slot) return;
      auto &job = *slot;
      if (job.images.valid() && job.images.wait_for(0ms) != std::future_status::ready) return;
      auto images = Json::object();
      const auto pc = computers.find(job.id);
      if (job.images.valid() && Clock::now() < job.expires && node.stream_epoch(job.id) == job.epoch &&
          pc != computers.end() && pc->second.can_preview && pc->second.blurred == job.blurred &&
          (job.size == PreviewSize::opening || pc->second.screens == job.screens) &&
          pc->second.recent()) images = job.images.get();
      status[name] = {{"id",job.id},{"all",job.size == PreviewSize::monitors},{"images",std::move(images)}};
      slot.reset();
    }

    void end_join(bool stopped, const std::string &reason = {}) {
      if (stopped && !sponsor.empty()) {
        auto cancel = node.join_request(sponsor);
        cancel["op"] = "cancelJoin";
        cancel["nonce"] = nonce;
        cancel["name"] = local_name();
        withdrawal.emplace(sponsor_endpoint, std::move(cancel));
      }
      join_stopped = stopped;
      sponsor.clear();
      sponsor_name.clear();
      clear_challenge();
      clear_failure();
      failure = reason;
    }

    void enroll(const Endpoint &peer) {
      // The PC that made the invitation may have let this one in already. Others would have to ask someone.
      if (peer.id != node.inviter() && Clock::now() - started < 6s) return;
      auto request = node.join_request(peer.id);
      std::string token;
      {
        std::lock_guard lock(mutex);
        if (join_stopped || (!sponsor.empty() && sponsor != peer.id)) return;
        token = nonce;
        if (!sponsor.empty()) {
          request["nonce"] = token;
          request["name"] = local_name();
          if (!credential.empty()) request["credential"] = std::exchange(credential, {});
        }
      }
      auto reply = network->request(peer, peer.id, request);
      std::lock_guard lock(mutex);
      if (token != nonce || join_stopped) return;
      if (!sponsor.empty() && Clock::now() >= join_deadline) {
        end_join(true, "join-timeout");
        return;
      }
      if (reply.at("ok") != true) {
        if (reply.value("elsewhere",false) && sponsor.empty()) return;  // Nobody there may decide about it.
        end_join(true, reply.value("limited",false) ? "limited" : "join-denied");
      } else if (reply.contains("copy")) {
        node.complete_join(peer.id, reply);
        end_join(false);
      } else {
        if (sponsor.empty()) {
          require(reply.value("begin",false));
          sponsor_endpoint = peer;
          sponsor = peer.id;
          sponsor_name = reply.at("name").get<std::string>();
          require(!sponsor_name.empty() && sponsor_name.size() <= 128);
          join_deadline = Clock::now() + 120s;
        } else {
          auto mode = reply.at("challenge").get<std::string>();
          require(mode == "ask" || mode == "pin" || mode == "password");
          if (challenge != mode) clear_challenge();
          challenge = mode;
          attempt = token;
          if (reply.value("rejected",false)) rejected = true;
        }
      }
    }

    void visit(const Endpoint &peer) {
      if (peer.id == node.id()) return;
      if (node.invited_by(peer.id)) enroll(peer);
      if (enrollment_only || !node.member(peer.id)) return;
      std::set<std::string> known;
      {
        std::lock_guard lock(mutex);
        if (auto it = computers.find(peer.id); it != computers.end()) known = it->second.heads;
      }
      const auto ask = [&](const std::set<std::string> &heads) {
        auto request = node.synchronize(peer.id, heads);
        request["name"] = local_name();
        return network->request(peer, peer.id, request);
      };
      auto reply = ask(known);
      if (reply.at("ok") != true && !known.empty()) reply = ask({});
      node.reconcile(peer.id, reply);
      auto name = reply.at("name").get<std::string>();
      node.remember(peer.id, name, reply.get<Device::Reach>());
      node.hear_of(reply.value("phones", std::map<std::string, std::string>{}));
      auto screens = reply.value("screens",Json::array());
      if (reply.contains("screenMaker")) require(reply.at("screenMaker").get_ref<const std::string &>().size() <= 255);
      require(screens.is_array() && screens.size() <= 32);
      std::set<std::string> ids;
      for (const auto &screen : screens) {
        const auto &id = screen.at("id").get_ref<const std::string &>();
        const auto &title = screen.at("name").get_ref<const std::string &>();
        require(screen.size() == 2 && valid_id(id) &&
                ids.insert(id).second && title.size() <= 255 &&
                std::ranges::none_of(title, [](unsigned char c) { return c < 32; }));
      }
      const auto version = reply.contains("version") ? Version::read(reply.at("version")).json() : Json();
      std::vector<Endpoint> others;
      for (const auto &other : reply.value("others", Json::array())) {
        Endpoint there{other.at("address").get<std::string>(), other.at("port").get<uint16_t>(), other.at("id").get<std::string>(), true};
        // Only another ChubbyLight, or a PC that someone took over could send this one anywhere in the house. Tests use other ports.
        if (there.id != node.id() && node.member(there.id) && (there.port == service_port || loopback(there.address))) others.push_back(std::move(there));
      }
      std::lock_guard lock(mutex);
      for (auto &other : others) {
        auto &there = hearsay[other.id];
        there.endpoint = std::move(other);
        there.by = name;
        there.until = Clock::now() + 30s;
      }
      computers[peer.id] = {peer, name, reply.at("heads").get<std::set<std::string>>(), Clock::now(), std::move(screens),
                            reply.value("sharing", false), reply.value("canPreview", false), reply.value("screensChanging", false),
                            reply.value("blurred", false), reply.value("screenMaker", Json()), reply.value("watching", std::string{}), version};
    }

    // For another PC that may not see everyone. What this one was only told goes no further.
    Json others(const std::string &asking) {
      auto list = Json::array();
      std::lock_guard lock(mutex);
      for (const auto &[id, pc] : computers)
        if (id != asking && !pc.endpoint.told && pc.recent()) list.push_back({{"id",id},{"address",pc.endpoint.address},{"port",pc.endpoint.port}});
      return list;
    }

    // Broadcasts get lost on a weak Wi-Fi. Ask PCs that were just here directly, those that only another PC sees, and through Tailscale
    // those that aren't at home, all at once so that one that has left delays none of the others.
    void visit_silent(const std::set<std::string> &reached) {
      std::vector<Endpoint> silent;
      {
        std::lock_guard lock(mutex);
        const auto now = Clock::now();
        auto known = reached;
        for (const auto &[id, pc] : computers)
          if (now - pc.seen < 30s && known.insert(id).second) silent.push_back(pc.endpoint);
        for (auto &[id, there] : hearsay) {
          if (now > there.until || now < there.next || known.contains(id)) continue;
          // There is often no way back into a hotspot, so this is not tried all the time.
          there.next = now + 60s;
          silent.push_back(there.endpoint);
        }
        for (const auto &[id, reach] : node.reach()) {
          if (reach.outside.empty() || known.contains(id)) continue;
          const auto there = hearsay.find(id);
          auto &next = outside_next[id];
          if (now < next || (there != hearsay.end() && now < there->second.until && !there->second.failed)) continue;
          next = now + 30s;
          silent.push_back({reach.outside, service_port, id, true});
        }
      }
      std::vector<std::jthread> visits;
      for (const auto &peer : silent)
        visits.emplace_back([this, &peer] {
          bool failed = false;
          try { visit(peer); }
          catch (const std::exception &) { failed = true; /* It has left, or can't be reached from here. */ }
          std::lock_guard lock(mutex);
          if (const auto there = hearsay.find(peer.id); there != hearsay.end() && peer.told) there->second.failed = failed;
        });
    }

    void wake(const std::string &id) {
      const auto known = node.reach();
      if (const auto pc = known.find(id); pc != known.end()) for (const auto &card : pc->second.cards) Transport::wake(card);
    }

    // A sleeping PC only hears calls in its own network, and this one may be somewhere else. So every PC that is awake calls as well.
    void wake_others() {
      std::vector<std::string> asleep;
      std::vector<Endpoint> awake;
      {
        std::lock_guard lock(mutex);
        const auto now = Clock::now();
        for (const auto &[id, pc] : computers)
          if (pc.recent(now)) {
            awake.push_back(pc.endpoint);
            waking.erase(id);
          }
        std::erase_if(waking, [now](const auto &pc) { return pc.second <= now; });
        for (const auto &[id, until] : waking) asleep.push_back(id);
      }
      if (asleep.empty()) return;
      std::vector<std::jthread> calls;
      for (const auto &peer : awake)
        calls.emplace_back([this, &peer, &asleep] {
          try { for (const auto &id : asleep) network->request(peer, peer.id, {{"op","wake"},{"id",id}}); }
          catch (const std::exception &) { /* An older version doesn't know how. */ }
        });
      try { for (const auto &id : asleep) wake(id); }
      catch (const std::exception &) { /* No network right now. */ }
    }

    void scan(uint16_t port, std::stop_token stop) {
      while (!stop.stop_requested()) {
        try {
          node.retry_sync();
          std::optional<std::pair<Endpoint,Json>> cancel;
          {
            std::lock_guard lock(mutex);
            cancel.swap(withdrawal);
          }
          if (cancel) network->request(cancel->first, cancel->first.id, cancel->second);
          std::set<std::string> reached;
          for (const auto &peer : network->discover(port)) {
            if (stop.stop_requested()) break;
            // The same PC can answer in several networks. The first way that works is the best one.
            if (reached.contains(peer.id)) continue;
            try {
              visit(peer);
              reached.insert(peer.id);
            } catch (const std::exception &) { /* No identity or presence from a failed handshake. */ }
          }
          if (!stop.stop_requested()) {
            // At the same time, or PCs that are on would count as gone meanwhile.
            const std::jthread calls([this] { wake_others(); });
            visit_silent(reached);
          }
        } catch (const std::exception &) { /* Network can temporarily disappear. */ }
        int ticks = 40;
        {
          std::lock_guard lock(mutex);
          if (!sponsor.empty()) {
            if (Clock::now() >= join_deadline) end_join(true, "join-timeout");
            else ticks = 5;
          }
        }
        for (int i = 0; i < ticks && !stop.stop_requested(); ++i) std::this_thread::sleep_for(100ms);
      }
    }

    void clear_failure() {
      failure.clear();
      failed_peer.clear();
      failed_session.clear();
    }

    void emergency_stop() {
      stop_viewers(true);
      host.disconnect();
    }

    // The stream whose window is in front of everything, or null.
    const Playback *in_front(HWND window = GetForegroundWindow()) {
      DWORD front = 0;
      GetWindowThreadProcessId(window, &front);
      for (const auto &[id, view] : viewers)
        if (!view.gone && std::ranges::find(view.processes, front) != view.processes.end()) return &view;
      return nullptr;
    }

    // The watched PC may itself show a stream. Then the shortcut means that one. It is asked once, and for a moment only. If it has
    // none, nobody waits for an answer and the stream closes at once.
    bool stop_inner() {
      std::shared_future<bool> stopped;
      {
        std::lock_guard lock(mutex);
        std::erase_if(questions, [](const auto &asked) { return asked.wait_for(0ms) == std::future_status::ready; });
        const auto view = in_front();
        const auto pc = view ? computers.find(view->peer) : computers.end();
        if (!network || pc == computers.end() || !view->nested) return false;
        // Keep the request alive after a timeout so destroying our future never blocks the shortcut.
        stopped = std::async(std::launch::async, [this, peer=pc->second.endpoint] {
          try { return network->request(peer, peer.id, {{"op","stopInner"}}).at("ok") == true; }
          catch (const std::exception &) { return false; }
        }).share();
        questions.push_back(stopped);
      }
      return stopped.wait_for(700ms) == std::future_status::ready && stopped.get();
    }

    // Pressed twice in a row, the shortcut stops everything at once. No other PC can get in its way.
    bool inner_first() {
      const auto last = pressed.exchange(Clock::now());
      return Clock::now() - last > 2s && stop_inner();
    }

    // The PC that watches us pressed the shortcut.
    Json close_inner(const std::string &peer) {
      const Json no = {{"ok",false}};
      if (!host.watched_by(peer)) return no;
      std::string session;
      {
        std::lock_guard lock(mutex);
        // Two PCs that watch each other would pass the question on forever. Whoever waits for an answer has none to give.
        if (std::ranges::any_of(questions, [](const auto &asked) { return asked.wait_for(0ms) != std::future_status::ready; })) return no;
        if (const auto view = in_front()) session = view->session;
      }
      if (session.empty()) return no;
      return {{"ok",stop_inner() || stop_viewers(false, session)}};
    }

    void set_step(uint64_t key, const std::string &step) {
      {
        std::lock_guard lock(mutex);
        auto &view = viewers.at(key);
        if (view.step == step) return;
        view.step = step;
      }
      changed();
    }

    void clear_challenge() {
      challenge.clear();
      attempt.clear();
      credential.clear();
      rejected = false;
    }

    void forget_attempt() {
      current = 0;
      clear_challenge();
    }

    // Never waits. The other PC may have vanished, and Privacy mode or another stream can't wait for it.
    bool stop_viewers(bool all, const std::string &session = {}) {
      std::lock_guard lock(mutex);
      bool found = false;
      for (auto &[id, view] : viewers) {
        if (view.gone) continue;
        if (!all && (session.empty() ? id != current : session != view.session)) continue;
        view.thread.request_stop();
        if (id == current) forget_attempt();
        found = true;
      }
      if (!session.empty() && !found) return false;
      if (!join_stopped && (all || session.empty())) clear_failure();
      return true;
    }

    void reap_viewers() {
      // A finished viewer still takes mutex to notify companions. Join after unlocking.
      std::vector<std::jthread> ending;
      std::lock_guard lock(mutex);
      std::erase_if(viewers, [&](auto &item) {
        if (!item.second.finished) return false;
        ending.push_back(std::move(item.second.thread));
        return true;
      });
    }

    Json connect(const Json &request) {
      require(network.has_value() && features.engine("Viewer"));
      auto id = request.at("id").get<std::string>();
      auto quality = Quality::read(request, features);
      std::lock_guard launching(mutex);
      // Publish the job under the same lock the emergency shortcut uses to stop every viewer.
      const auto epoch = node.stream_epoch(id);
      require(epoch && (!current || !viewers.at(current).processes.empty()));
      for (const auto &[key, view] : viewers)
        require(view.gone || view.closing || view.peer != id || view.thread.get_stop_token().stop_requested());
      const auto &pc = computers.at(id);
      require(pc.recent());
      const auto &peer = pc.endpoint;
      quality.name = node.members().at(id);
      const auto key = ++last_view;
      auto &view = viewers[key];
      try {
        view.peer = id;
        view.name = quality.name;
        Json reply = {{"ok",true},{"session",view.session}};
        view.thread = std::jthread([this,key,peer,quality=std::move(quality),epoch](std::stop_token stop) mutable {
          play(key, peer, quality, epoch, stop);
        });
        current = key;
        clear_failure();
        return reply;
      } catch (...) {
        viewers.erase(key);
        throw;
      }
    }

    // One attempt to watch. Returns the reason if it didn't end the way someone here wanted.
    std::string watch(uint64_t key, const Endpoint &peer, const Quality &quality, uint64_t epoch, std::stop_token stop,
                      bool again, bool &shown, Clock::time_point &last_contact) {
      Viewer viewer(*network, peer, node, epoch);
      std::atomic_bool rendered = false;
      auto error = viewer.open(runtime(), quality, stop, [this,key,&peer,epoch](const auto &cert, const auto &mode, bool wrong) {
        std::lock_guard lock(mutex);
        require(current == key && node.stream_epoch(peer.id) == epoch);
        if (challenge != mode) {
          clear_challenge();
          challenge = mode;
          if (!mode.empty()) attempt = cert;
        }
        if (wrong) rejected = true;
        return std::exchange(credential, {});
      }, again, [&](const std::string &step) { set_step(key, step); });
      if (error.empty()) {
        // SDL can capture the shortcut instead of Windows. Never wait for a network renewal to stop
        // hosting, or to tell the launcher that a picture appeared or is about to close.
        std::jthread monitor([&](std::stop_token done) {
          bool stopped = false, asked = false, closing = false, ending = false, connected = false;
          for (;;) {
            const bool finalCheck = done.stop_requested();
            if (stop.stop_requested()) {
              if (!std::exchange(ending, true)) viewer.stop();
              else if (viewer.closed()) {
                std::lock_guard lock(mutex);
                viewers.at(key).gone = true;
              }
            }
            if (!connected && viewer.connected()) {
              connected = true;
              set_step(key, "picture");
            }
            if (!rendered && viewer.playing()) {
              {
                std::lock_guard lock(mutex);
                viewers.at(key).processes = viewer.processes();
              }
              rendered = true;
              tell_companions();
              changed();
            }
            if (!closing && viewer.closing()) {
              closing = true;
              {
                std::lock_guard lock(mutex);
                viewers.at(key).closing = true;
              }
              changed();
            }
            // The viewer itself caught the shortcut. It waits a moment for a yes, and quits by itself after a second press.
            if (!asked && !stopped && viewer.emergency_stop()) {
              asked = true;
              if (inner_first()) {
                try { viewer.stay(); }
                catch (const std::exception &) { viewer.stop(); }
              } else {
                stopped = true;
                emergency_stop();
              }
            }
            if (!stopped && viewer.emergency_again()) {
              stopped = true;
              emergency_stop();
            }
            if (finalCheck) return;
            std::this_thread::sleep_for(20ms);
          }
        });
        std::jthread activity;
        auto timeout = Clock::now() + 30s;
        auto next = Clock::now() + 2500ms;
        bool retrying = false;
        while (!stop.stop_requested()) {
          auto code = viewer.exit_code();
          if (code != STILL_ACTIVE) {
            if (code || !rendered) error = "client-" + std::to_string(code);
            break;
          }
          if (!rendered && Clock::now() > timeout) {
            error = "no-video";
            break;
          }
          if (Clock::now() >= next) {
            try {
              if (!viewer.renew()) {
                error = "ended";
                break;
              }
              if (rendered && !activity.joinable() && viewer.has_activity() && features.shows_watchers() && !node.stopped("Shared control"))
                activity = std::jthread([&](std::stop_token done) { viewer.follow_activity(done); });
              if (activity.joinable() && (!viewer.has_activity() || node.stopped("Shared control"))) activity = {};
              last_contact = Clock::now();
              retrying = false;
              {
                std::lock_guard lock(mutex);
                viewers.at(key).nested = viewer.nested();
              }
              // It also tells whether a game over there has captured the mouse.
              next = Clock::now() + 1000ms;
            } catch (const std::exception &) {
              // Retry only a lost response on the existing lease. A denial is final.
              if (retrying || !rendered) throw;
              retrying = true;
              next = Clock::now() + 500ms;
            }
          }
          std::this_thread::sleep_for(100ms);
        }
      }
      viewer.close();
      shown = rendered;
      return viewer.farewell().empty() ? error : viewer.farewell();
    }

    void play(uint64_t key, const Endpoint &peer, Quality &quality, uint64_t epoch, std::stop_token stop) {
      std::string error;
      auto last_contact = Clock::now();
      try {
        // A stream that was just stopped may have shown another screen of this PC. Let it say goodbye first.
        auto previous = [&] {
          std::lock_guard lock(mutex);
          return std::ranges::any_of(viewers, [&](const auto &item) {
            return item.first != key && item.second.peer == peer.id && !item.second.finished;
          });
        };
        while (!stop.stop_requested() && previous()) std::this_thread::sleep_for(20ms);
        if (quality.routes.size() == 1 && !quality.desktop && !quality.exclusive)
          quality.sharedScreen = host.shared_screen(peer.id);
        bool shown = false;
        error = watch(key, peer, quality, epoch, stop, false, shown, last_contact);
        // Quick Play can race the last virtual screen going away. Never substitute a named monitor.
        auto &route = quality.routes.front();
        if (error == "screen-missing" && !shown && route.screen.empty() && route.feature.empty() && !stop.stop_requested()) {
          visit(peer);
          {
            std::lock_guard lock(mutex);
            const auto &pc = computers.at(peer.id);
            const auto maker = features.screen_maker();
            if (!pc.sharing && !pc.changing && pc.screens.empty() && !maker.empty() && pc.screen_maker == maker)
              route.feature = maker;
          }
          if (!route.feature.empty() && !stop.stop_requested())
            error = watch(key, peer, quality, epoch, stop, false, shown, last_contact);
        }
        // A host that is ready doesn't test the graphics card again without a reason, see host/graphics.cpp. If a stream
        // fails before its first picture all the same, try once more with a new host, which tests everything. The other PC
        // refuses if someone stopped the first attempt there. Then that one's reason stays.
        const auto host_failed = [&] { return std::ranges::any_of(std::array{"client-3","client-4","client-6","no-video","ended"},
                                                                  [&](const char *code) { return error == code; }); };
        if (!shown && host_failed() && !stop.stop_requested())
          if (const auto second = watch(key, peer, quality, epoch, stop, true, shown, last_contact); second != "denied") error = second;
      } catch (const std::exception &) { error = "unavailable"; }
      std::unique_lock lock(mutex);
      auto &view = viewers.at(key);
      view.gone = view.finished = true;
      if (current == key && !stop.stop_requested()) {
        // A stopped media worker alone says nothing about the authenticated peer.
        if (error == "unavailable") {
          auto pc = computers.find(peer.id);
          if (pc != computers.end() && pc->second.seen <= last_contact) computers.erase(pc);
        }
        failure = error;
        failed_peer = peer.id;
        failed_session = view.session;
      }
      if (current == key) forget_attempt();
      lock.unlock();
      tell_companions();
      changed();
    }

    bool has_viewers() const {
      return std::ranges::any_of(viewers, [](const auto &view) { return !view.second.gone; });
    }

    // Only the installed service can do that, and only while nothing is on the screen that it would end.
    Json install(const std::string &file) {
      const auto refuse = [](const char *reason) -> Json { return {{"ok",false},{"reason",reason}}; };
      const auto wanted = node.due();
      const auto feature = features.installer();
      if (!wanted || feature.empty() || node.stopped(feature) || !system_rights() || !theirs(runtime().parent_path() / "device")) return refuse("unwanted");
      const std::unique_lock turn(updating, std::try_to_lock);
      if (!turn || installs()) return refuse("busy");
      const auto busy = [&] {
        if (channels.busy()) return true;
        std::lock_guard lock(mutex);
        return host.viewers() || has_viewers();
      };
      if (busy()) return refuse("busy");
      bool late = false;
      try {
        installer = install_version(runtime(), std::u8string(file.begin(), file.end()), *wanted, features.version().features, owner(runtime().parent_path() / "device"), [&] {
          // It took a while to copy and check it. Someone may have begun something.
          require(!(late = busy()));
          node.settle(*wanted);
        });
        return {{"ok",true}};
      } catch (const std::exception &) { return refuse(late ? "busy" : "invalid"); }
    }

    // A program of a feature on this PC wants to reach the same feature on another PC, or to know which PCs there are.
    void serve_program(std::unique_ptr<LocalPipe> pipe, std::stop_token stop) {
      std::string line;
      // Our own programs ask at once. Nobody else may hold up the end of this station.
      const auto start = GetTickCount64();
      while (line.find('\n') == line.npos) {
        const auto waited = GetTickCount64() - start;
        if (line.size() > 4096 || waited >= 2000 || stop.stop_requested() || !pipe->read(line, DWORD(2000 - waited))) return;
      }
      const auto request = Json::parse(line);
      Json answer;
      Endpoint peer;
      if (request.contains("install")) answer = install(request.at("install").get<std::string>());
      else if (request.contains("computers")) {
        answer = {{"ok",true},{"computers",Json::array()}};
        std::lock_guard lock(mutex);
        for (const auto &[id, name] : node.members()) {
          if (node.is_phone(id)) continue;
          const auto pc = computers.find(id);
          answer["computers"].push_back({{"id",id},{"name",name},{"online",pc != computers.end() && pc->second.recent()}});
        }
      } else {
        const auto &id = request.at("to").get_ref<const std::string &>();
        const auto &feature = request.at("feature").get_ref<const std::string &>();
        std::lock_guard lock(mutex);
        const auto pc = computers.find(id);
        if (!features.program(feature)) answer = {{"ok",false},{"reason","missing"}};
        else if (!network || !node.member(id) || pc == computers.end()) answer = {{"ok",false},{"reason","unreachable"}};
        else {
          peer = pc->second.endpoint;
          answer = {{"op","channel"},{"feature",feature}};
        }
      }
      if (peer.id.empty()) pipe->write(answer.dump() + "\n");
      else network->pass_on(peer, peer.id, answer, pipe->take(), stop);
    }

    Json status() {
      Json list = Json::array();
      std::lock_guard lock(mutex);
      const auto reach = node.reach();
      const auto audience = host.audience().at("watching");
      const auto members = node.members();
      for (const auto &[id,name] : members) {
        auto pc = computers.find(id);
        bool online = pc != computers.end() && pc->second.recent() && node.reachable(id);
        // A phone can have rights here like any PC, so it is in the same list.
        list.push_back({{"id",id},{"name",name},{"online",online},{"phone",node.is_phone(id)},{"rule",node.rule(id)},
                        {"canPreview",online && pc->second.can_preview && !pc->second.screens.empty() && node.stream_epoch(id) != 0},
                        {"screens", online ? pc->second.screens : Json::array()}, {"sharing",online && pc->second.sharing},
                        {"screensChanging",online && pc->second.changing},
                        {"screenMaker",online ? pc->second.screen_maker : Json()},
                        {"blurred",online && pc->second.blurred},
                        {"hosts",!reach.contains(id) || reach.at(id).hosts},
                        {"watching",online ? pc->second.watching : ""},{"viewing",std::ranges::find(audience, Json(id)) != audience.end()},
                        {"version",pc != computers.end() ? pc->second.version : Json()}});
        // It is on, but behind the hotspot of another PC, and only that one gets there.
        const auto there = hearsay.find(id);
        if (!online && there != hearsay.end() && there->second.failed && Clock::now() < there->second.until) list.back()["behind"] = there->second.by;
        else if (const auto known = reach.find(id); !online && known != reach.end() && !known->second.cards.empty()) {
          list.back()["wakes"] = true;
          const auto sent = waking.find(id);
          list.back()["waking"] = sent != waking.end() && sent->second > Clock::now() + 45s;
        }
      }
      auto streams = Json::array();
      for (const auto &[key, view] : viewers) {
        if (view.gone) continue;
        streams.push_back({{"session",view.session},{"peer",view.peer},{"name",view.name},{"playing",!view.processes.empty()},
                           {"closing",view.closing},{"windows",view.processes},{"step",view.step}});
      }
      const auto latest = viewers.find(current);
      const auto active = latest == viewers.end() || latest->second.gone ? nullptr : &latest->second;
      Json incoming = node.join_prompts();
      for (const auto &item : node.prompts()) {
        // Not only from those this PC reaches. One behind a hotspot can ask, too.
        const auto member = members.find(item.peer);
        const auto name = member == members.end() ? item.peer.substr(0,8) : member->second;
        incoming.push_back({{"id",item.peer},{"name",name},{"certificate",item.certificate},
                            {"rule",item.pin.empty() ? "ask" : "pin"},{"pin",item.pin}});
        incoming.back().update(host.wanted_feature(item.peer, item.certificate));
      }
      // Each brings its page for the launcher in its own file.
      auto pages = Json::object();
      for (const auto &[name, file] : features.usable()) pages[name] = file.filename().string();
      auto version = features.version().list.empty() ? Json() : features.version().json();
      if (features.offered()) version["offered"] = features.offered();
      Json status = {{"ok",true},{"active",node.active()},{"id",node.id()},{"name",local_name()},
              {"features",pages},{"damagedFeatures",features.damaged()},{"hosts",features.engine("Host") != nullptr},{"views",features.engine("Viewer") != nullptr},
              {"version",version},
              {"paused",node.paused()},{"pauseMinutes",node.hosting_minutes()},{"privacyUnsaved",!node.privacy_saved()},{"previewMode",node.preview_mode()},
              {"offline",!network},{"closed",closed()},{"storageBlocked",node.storage_blocked()},{"hive",node.hive_info()},{"computers",list},{"viewers",host.viewers()},
              {"streams",streams},{"watching",active ? active->peer : ""},
              {"joining",sponsor_name},{"retryJoin",join_stopped},{"admitted",node.awaiting_confirmation()},
              {"defaultRule",node.rule("")},{"incoming",incoming},{"challenge",challenge},
              {"attempt",attempt},{"credentialRejected",rejected},{"playing",active && !active->processes.empty()},{"error",failure},
              {"welcomed",welcome.state()},{"knocking",welcome.knocking()},{"errorPeer",failed_peer},{"errorSession",failed_session},{"hostOptions",node.host_options()},{"channels",channels.status()}};
      take_preview(status, preview, "preview");
      take_preview(status, opening, "opening");
      return status;
    }

  public:
    void serve_program(std::unique_ptr<LocalPipe> pipe) {
      std::lock_guard lock(mutex);
      std::erase_if(outgoing, [](const auto &item) { return item.finished.load(); });
      if (outgoing.size() >= 64) return;
      auto &item = outgoing.emplace_back();
      try {
        item.thread = std::jthread([this, &item, pipe=std::move(pipe)](std::stop_token stop) mutable {
          try { serve_program(std::move(pipe), stop); }
          catch (const std::exception &) { /* Its pipe closes, and it knows. */ }
          item.finished = true;
        });
      } catch (...) {
        outgoing.pop_back();
        throw;
      }
    }

    // The features that accompany streams get to know what is on the screen.
    void tell_companions() {
      std::lock_guard telling(companions);
      auto streams = Json::array();
      {
        std::lock_guard lock(mutex);
        for (const auto &[key, view] : viewers)
          if (!view.gone && !view.processes.empty()) streams.push_back({{"peer",view.peer},{"windows",view.processes}});
      }
      channels.watching(streams);
    }

    void remember_watchers() {
      std::set<std::string> watching;
      for (const auto &[id, name] : node.members()) if (host.watched_by(id)) watching.insert(id);
      channels.watched_by(watching);
    }

    // The features that show it to the user here get to know who watches.
    void tell_audience() {
      if (!features.shows_watchers()) return;
      const auto now = host.audience();
      const auto members = node.members();
      auto watching = Json::array();
      int control = 0, typing = -1;
      bool moving = false;
      for (const auto &peer : now.at("watching")) {
        const auto member = members.find(peer.get<std::string>());
        if (member == members.end()) continue;
        if (peer == now.at("control")) { control = int(watching.size()); moving = now.at("moving"); }
        if (peer == now.at("typing")) typing = int(watching.size());
        // This PC isn't in its own list, but counts everywhere else.
        watching.push_back({{"name",member->second},{"number",std::distance(members.begin(), member) + (node.id() < member->first)}});
      }
      const auto local = channels.audience({{"watching",watching},{"control",control},{"moving",moving},{"typing",typing},{"screens",now.at("screens")}});
      if (!local.empty()) host.local_activity(local);
    }

    // The program that installed this version may still be there for a moment.
    void clean_up() {
      const std::unique_lock turn(updating, std::try_to_lock);
      if (!turn || installs()) return;
      clean_after_update(runtime());
      // It may also have failed before it stopped this service. Then this is still the version that runs here.
      try { settle_in(node, features); }
      catch (const std::exception &) { /* The disk is full. It applies anyway. */ }
    }

    // Whether a launcher is there. Without one nobody can answer a question, and what this PC watched was theirs to see.
    void attend(bool there) {
      host.attended = there;
      if (!there) {
        welcome.close();
        stop_viewers(true);
      }
    }

    bool offline() const { return !network; }

    // Without an address it is offline.
    Station(Device &device, const Features &installed, Channels &door, Welcome &guests, std::function<void()> notify, const std::string &address, uint16_t port,
            uint16_t listen, uint16_t search, bool enrolling = false) :
      node(device), features(installed), channels(door), welcome(guests), enrollment_only(enrolling), host(node, features, address), changed(std::move(notify)) {
      if (address.empty()) return;
      network.emplace(node.identity(), address, port, listen, enrolling ? Transport::Handler{} : [this](EVP_PKEY *key, const Json &request) -> Reply {
        const auto &op = request.at("op");
        if (op == "activity") return host.activity(device_id(key), request.at("certificate"), local_name());
        if (op == "stopInner") return close_inner(device_id(key));
        if (op == "welcome") return welcome.answer(device_id(key), request);
        if (op == "wake") {
          require(node.member(device_id(key)));
          wake(request.at("id").get<std::string>());
          return Json{{"ok",true}};
        }
        if (op == "channel") {
          const auto id = device_id(key);
          return channels.open(id, request, host.watched_by(id));
        }
        auto response = host.handle(key, request);
        if (response.at("ok") != true) return response;
        if (op == "sync" || response.contains("begin")) response["name"] = local_name();
        if (op == "sync") {
          response["others"] = others(device_id(key));
          response["phones"] = node.phones();
          for (const auto &one : local_networks()) if (is_tailscale(one.address)) response["outside"] = dotted(one.address);
          response["cards"] = own_cards();
          if (!features.version().list.empty()) response["version"] = features.version().json();
          response["hosts"] = features.engine("Host") != nullptr;
        }
        // Whoever may see this PC may go straight to the one it is watching.
        if (response.value("canPreview", false)) {
          std::lock_guard lock(mutex);
          if (const auto view = in_front()) response["watching"] = view->peer;
        }
        // The foreground stream can change faster than this is asked again.
        if (op == "renew") {
          std::lock_guard lock(mutex);
          response["stream"] = has_viewers();
        }
        // Check once, as the second viewer opens. Never interrupt an established stream.
        if ((op == "open" || op == "poll") && response.value("ready", false)) {
          const auto window = GetForegroundWindow();
          std::string peer;
          {
            std::lock_guard lock(mutex);
            if (const auto view = in_front(window); view && !view->closing && view->processes.size() == 1)
              peer = view->peer;
          }
          if (!peer.empty() && peer == device_id(key)) {
            MONITORINFOEXW screen{};
            screen.cbSize = sizeof(screen);
            if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONULL), &screen) &&
                host.shared_screen(peer, request.at("certificate").get<std::string>()) == screen.szDevice)
              response["reflection"] = true;
          }
        }
        return response;
      });
      if (search) discovery = std::jthread([this,search](std::stop_token stop) { scan(search,stop); });
    }

    ~Station() {
      discovery.request_stop();
      if (network) network->stop_listening();
      host.disconnect(DesktopHost::End::lost);
      stop_viewers(true);
      std::list<Outgoing> leaving;
      std::vector<std::jthread> ending;
      {
        std::lock_guard lock(mutex);
        for (auto &[id, view] : viewers) ending.push_back(std::move(view.thread));
        leaving.swap(outgoing);
      }
      for (auto &item : leaving) item.thread.request_stop();
      leaving.clear();
      ending.clear();
      if (discovery.joinable()) discovery.join();
      try {
        if (!sponsor.empty()) end_join(true);
        if (withdrawal && network) network->request(withdrawal->first, withdrawal->first.id, withdrawal->second);
      } catch (const std::exception &) { /* The sponsor also expires abandoned requests. */ }
    }

    Json local(const Json &request) {
      reap_viewers();
      const auto &op = request.at("op");
      if (enrollment_only && op == "confirmRejoin") {
        std::lock_guard lock(mutex);
        node.confirm_rejoin();
        return {{"ok",true},{"active",true}};
      }
      if (enrollment_only && op != "status" && op != "credential" && op != "cancelJoin") return {{"ok",false}};
      if (op == "preview") {
        request_preview(request.at("id").get<std::string>(), request.value("all",false), request.value("screen",std::string{}));
        return {{"ok",true}};
      }
      if (op == "status") return status();
      if (op == "connect") {
        try { return connect(request); }
        catch (const std::exception &) { return {{"ok",false},{"launchFailed",true}}; }
      }
      if (op == "showViewer") {
        std::lock_guard lock(mutex);
        for (const auto &[key, view] : viewers)
          if (!view.processes.empty() && !view.gone && !view.closing && request.at("session") == view.session)
            return {{"ok",true},{"showViewer",view.processes.front()},{"windows",view.processes}};
        return {{"ok",false},{"stale",true}};
      }
      if (op == "welcome") try {
        if (request.contains("guest")) {
          const std::string guest = request.at("guest");
          require(welcome.decide(guest, request.at("yes")));
          // The yes also counts for the Hive. Nobody is asked about the same PC twice.
          if (request.at("yes") == true) node.let_in(guest);
          return {{"ok",true}};
        }
        if (request.contains("page")) {
          welcome.serves(request.at("page").get<uint16_t>());
          return {{"ok",true}};
        }
        welcome.close();
        if (!request.contains("command")) return {{"ok",true}};
        const auto made = node.manage(request.at("command"));
        auto addresses = Json::array();
        // Whoever comes in does so at home.
        if (network) for (const auto &one : open_networks()) if (is_private(one.address)) addresses.push_back(dotted(one.address));
        return {{"ok",true},{"welcome",{{"code",welcome.open(Json::parse(made.at("invitation").get<std::string>()), request.at("phone"))},{"id",node.id()},{"port",network ? network->port() : 0},
                {"addresses",addresses},{"features",features.version().features},
                {"file",Parcel{node.id(), local_name(), made.at("root")}.json().dump()}}}};
      } catch (const Device::Refused &why) { return {{"ok",false},{"management",true},{"reason",why.what()}}; }
      catch (const std::exception &) { return {{"ok",false},{"management",true}}; }
      if (op == "manage") {
        try {
          auto result = node.manage(request.at("command"));
          host.check();  // A removed PC loses its stream now.
          return result;
        }
        catch (const std::exception &error) {
          Json answer = {{"ok",false},{"management",true},{"published",request.at("command").at("op") == "published"}};
          if (const auto why = dynamic_cast<const Device::Refused *>(&error)) answer["reason"] = why->what();
          return answer;
        }
      }
      if (op == "cancelJoin" || op == "retryJoin") {
        std::lock_guard lock(mutex);
        require(!node.active());
        if (op == "cancelJoin") {
          require(request.at("attempt") == nonce && !sponsor.empty());
          end_join(true, "join-cancelled");
        } else {
          require(join_stopped);
          nonce = random_secret();
          end_join(false);
        }
      } else if (op == "disconnect") {
        std::string session;
        if (request.contains("session")) {
          session = request.at("session").get<std::string>();
          require(!session.empty());
        }
        if (!stop_viewers(false, session)) return {{"ok",false},{"stale",true}};
      } else if (op == "sessionLocked") host.locked();
      else if (op == "farewell") host.farewell(request.value("leaving",true));
      else if (op == "stopSharing") host.disconnect();
      else if (op == "sessionInactive") host.disconnect(DesktopHost::End::inactive);
      else if (op == "disconnectAll") {
        if (request.value("shortcut",false) && inner_first()) return {{"ok",true}};
        host.disconnect();
        stop_viewers(true);
      } else if (op == "pause" || op == "pauseHosting") {
        int hours = 0;
        if (op == "pauseHosting") {
          const auto &value = request.at("hours");
          require(value.is_number_integer() && value.get<double>() >= -1 && value.get<double>() <= 4);
          hours = value.get<int>();
        }
        const bool enabled = op == "pause" ? request.at("enabled").get<bool>() : hours != 0;
        bool saved = true;
        try {
          if (op == "pause") node.pause(enabled);
          else saved = node.pause_hosting(hours);
        } catch (const std::exception &) {
          if (enabled) host.disconnect();
          return {{"ok",false},{"pauseError","storage"},{"privacyUnsaved",!node.privacy_saved()}};
        }
        if (enabled) host.disconnect();
        if (!saved) return {{"ok",false},{"pauseError","restart"}};
      } else if (op == "previewMode") {
        node.set_preview_mode(request.at("mode"));
      } else if (op == "hostOptions") {
        if (node.set_host_options(request.at("options"))) host.disconnect();
      } else if (op == "setRule") {
        host.set_rule(request.at("id"), request.at("rule"), request.at("password").get_ref<const std::string &>());
      } else if (op == "answer") {
        auto purpose = request.value("joining", false) ? "join" : "open";
        try { require(node.answer({request.at("id"), request.at("certificate"), purpose}, request.at("allow").get<bool>(), request.value("password", std::string{}))); }
        catch (const Device::Refused &why) { return {{"ok",false},{"management",true},{"reason",why.what()}}; }
      } else if (op == "credential") {
        std::lock_guard lock(mutex);
        const auto &value = request.at("value").get_ref<const std::string &>();
        if (request.at("attempt") != attempt || request.at("challenge") != challenge)
          return {{"ok",false},{"stale",true}};
        require((challenge == "pin" || challenge == "password") && credential.empty() && !value.empty() && value.size() <= 3072);
        credential = value;
        rejected = false;
      } else if (op == "wake") {
        const auto id = request.at("id").get<std::string>();
        {
          std::lock_guard lock(mutex);
          waking[id] = Clock::now() + 60s;
        }
        wake(id);
      } else if (op == "receiveFeature") {
        const auto &mask = request.at("mask");
        require(mask.is_number_unsigned() && mask <= 3);
        channels.set_receive(request.at("feature"), request.at("id"), mask.get<unsigned>());
      } else if (op == "allowFeature") {
        channels.allow(request.at("id"), request.at("feature"), request.at("enabled"));
      } else if (op == "forgetFeature") {
        node.forget(request.at("feature"));
      } else if (op == "stopFeature") {
        channels.stop(request.at("feature"), request.at("enabled"));
      } else return {{"ok",false}};
      return {{"ok",true}};
    }
  };

  int run(int argc, wchar_t **argv) {
    require(argc >= 3);
    const auto action = std::wstring_view(argv[1]);
    if (action == L"service") return windows_service(program(), {argv + 2, argv + argc});
    const bool installed = action == L"serve" && system_rights();
    // Only Windows itself and administrators can read the identity of an installed PC.
    const fs::path directory = installed ? runtime().parent_path() / "device" : fs::absolute(argv[2]);
    if (action == L"inspect" && argc == 4) {
      const auto file = read_invitation(argv[3]);
      std::optional<Device> node;
      if (fs::exists(directory / L"profile.bin")) node.emplace(directory);
      std::cout << purpose(node ? &*node : nullptr, file) << std::endl;
      return 0;
    }
    if (action == L"activate" && argc == 4) {
      Device node(directory);
      node.activate(read_invitation(argv[3]));
      return 0;
    }
    // Who may stream from a PC that isn't set up yet. Setup asks before it joins, so nobody else ever decides that.
    if (action == L"choose" && argc == 3) {
      std::string line;
      require(std::getline(std::cin, line) && line.size() <= 16384);
      const auto choice = Json::parse(line);
      Device node(directory);
      node.set_rule("", choice.at("rule"), choice.at("password").get_ref<const std::string &>());
      node.set_preview_mode(choice.at("previews"));
      std::cout << node.id() << std::endl;
      return 0;
    }
    // Both run with the rights of the user: a new PC gets the program, and then the invitation if someone here says yes.
    if (action == L"offer" || action == L"fetch") {
      const int most = action == L"offer" ? 3 : 4;
      require(argc == most || argc == most + 2);
      const auto address = argc == most ? "0.0.0.0" : fs::path(argv[most]).string();
      const auto port = argc == most ? (action == L"offer" ? download_port : discovery_port) : static_cast<uint16_t>(number(argv[most + 1],65535));
      if (action == L"offer") {
        offer_download(directory, local_name(), address, port, [](uint16_t port) { std::cout << port << std::endl; },
                       [] { std::cin.ignore(std::numeric_limits<std::streamsize>::max()); });
        return 0;
      }
      // The key it knocks with is the one it joins with, see Setup.cpp for the name of the folder.
      const Device node(fs::absolute(argv[3]) / ("joining-" + Parcel::read(directory).root));
      Transport network(node.identity(), address, 0, 0, {});
      std::string page;
      const auto result = fetch_invitation(network, directory, local_name(), port, page);
      std::cout << page << std::endl;
      return 10 + int(result);
    }
    if (action == L"run" && argc == 3) relay(program(), directory);
    const auto closing = installed ? service_closing() : LocalHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    auto closes = [&](DWORD wait) { return WaitForSingleObject(closing.get(), wait) == WAIT_OBJECT_0; };
    std::unique_ptr<LocalPipe> control;
    std::atomic_bool connected = !installed;
    const auto meet = [&](DWORD timeout) {
      ULONG session = 0;
      if (!control->accept(timeout) || !GetNamedPipeClientSessionId(control->get(), &session)) return false;
      set_launcher(session, owner(directory));
      return true;
    };
    if (installed) {
      // The identity comes from the user who set this PC up, as soon as they are there. Never make a new one here.
      const auto start = GetTickCount64();
      while (!fs::exists(directory / L"profile.bin")) {
        if (user_token() && theirs(directory)) take_over(user_folder(argv[2]) / "device", directory);
        if (fs::exists(directory / L"profile.bin")) break;
        if (closes(1000) || (!starts_with_windows(argv[2]) && GetTickCount64() - start > 30000)) return quit;
      }
    }
    bool enroll = action == L"enroll";
    const int offset = enroll ? 4 : 3;
    require((enroll || installed || action == L"run") && (argc == offset || argc == offset + 4));
    // Joining a Hive needs none of them.
    const auto features = enroll ? Features() : Features(runtime());
    Device node(directory);
    try { if (installed) node.belongs_to(fs::path(owner(directory)).string()); }
    catch (const std::exception &) { /* The disk is full. It applies anyway, and gets saved later. */ }
    // The first start after an installation. If this can't tell its features, or whoever could do something here before still could, it doesn't work.
    if (const auto mark = directory / L"settle"; installed && fs::exists(mark)) {
      require(!features.version().list.empty());
      std::string how;
      std::ifstream(mark) >> how;
      // ChubbyLight was removed from this PC and is back. Whoever was blocked stays blocked, and nobody else gets in as before.
      if (how != "new") node.keep_only({});
      settle_in(node, features);
      fs::remove(mark);
    } else try { settle_in(node, features); }
    catch (const std::exception &) { /* The same. */ }
    if (installed) {
      // From here on it counts as working, see packaging/windows_install.cpp. So what an installation changed is settled before.
      while (!(control = LocalPipe::create(control_pipe(argv[2]), owner(directory), closing.get()))) if (closes(1000)) return 1;
      // Without "Start with Windows" it only runs for the launcher, and shares nothing before that is there.
      if (!starts_with_windows(argv[2]) && !(connected = meet(30000))) return quit;
    }
    if (enroll && node.activate(read_invitation(argv[3]))) {
      std::cout << Json{{"ok",true},{"active",true}}.dump() << std::endl;
      return 0;
    }
    const bool automatic = argc == offset;
    const auto port_at = [&](int index, uint16_t fallback) {
      return automatic ? fallback : static_cast<uint16_t>(number(argv[offset + index], 65535));
    };
    const auto port = port_at(1, service_port), listen = port_at(2, discovery_port), search = port_at(3, discovery_port);
    // The launcher opts in to a line without a request whenever a picture appears or closes.
    // It answers with its usual status request, so state still has a single source.
    std::mutex output;
    std::atomic_bool watched = false;
    auto print = [&](const Json &message) {
      std::lock_guard lock(output);
      if (!connected) return;
      if (control) control->write(message.dump() + "\n");
      else std::cout << message.dump() << std::endl;
    };
    std::string received;
    auto next_line = [&](std::string &line) {
      if (!control) return bool(std::getline(std::cin, line));
      for (;;) {
        if (const auto end = received.find('\n'); end != received.npos) {
          line = received.substr(0, end);
          received.erase(0, end + 1);
          return true;
        }
        if (received.size() > 65536 || !control->read(received)) return false;
      }
    };
    auto notify = [&] { if (watched) print({{"ok",true},{"changed",true}}); };
    // Longer than any station, so a short break of the network doesn't end what is going on.
    Channels channels(node, features, directory);
    Welcome welcome;
    std::optional<Station> station;
    bool failed = false;
    auto open_at = [&](const std::string &address) { station.emplace(node,features,channels,welcome,notify,address,port,listen,search,enroll); };
    // It listens in all networks, so nothing changes while the PC moves from one to another. Only without any it is offline.
    auto refresh = [&] {
      bool offline = true;
      try {
        // While another Windows user is at the PC, it shares nothing.
        offline = !theirs(directory) || local_networks().empty();
      } catch (const std::exception &) {
        // The list of cards changed at this very moment. What runs goes on until the next look.
        if (station) return false;
      }
      if (station && station->offline() == offline) return failed = false;
      if (station) {
        station.reset();
        node.network_changed();
      }
      failed = false;
      if (!offline) try { open_at("0.0.0.0"); }
      catch (const std::exception &) { failed = true; /* Another program has the port. */ }
      if (offline || failed) open_at({});
      station->attend(connected);
      return true;
    };
    auto open_station = [&] {
      if (automatic) refresh();
      else open_at(fs::path(argv[offset]).string());
    };
    open_station();
    // What has to happen without anyone asking. A command and this never run at the same time.
    std::mutex turn;
    std::atomic<int> result = installed ? 1 : 0;
    bool changed = false;
    std::jthread clock([&] {
      bool mine = theirs(directory);
      for (int quarter = 1; !closes(250); ++quarter) {
        if (std::unique_lock lock(turn, std::try_to_lock); lock && station) station->tell_audience();
        if (quarter % 4) continue;
        const int second = quarter / 4;
        channels.check();
        if (std::unique_lock lock(turn, std::try_to_lock); lock && station) station->remember_watchers();
        const bool switched = theirs(directory) != mine;
        if (!switched && second % 5) continue;
        mine ^= switched;
        std::lock_guard lock(turn);
        node.retry_privacy();
        if (installed && station) station->clean_up();
        if (automatic && refresh()) changed = true;
      }
    });
    // Programs of the features on this PC reach other PCs through this pipe.
    std::jthread door;
    if (!features.usable().empty()) door = std::jthread([&] {
      const auto name = L"Features." + directory.lexically_normal().parent_path().filename().wstring();
      const auto user = installed ? owner(directory) : user_id(own_token().get());
      while (!closes(0)) {
        auto pipe = LocalPipe::create(name, user, closing.get(), true);
        if (!pipe) closes(1000);
        else if (pipe->accept(INFINITE)) {
          std::lock_guard lock(turn);
          try { if (station) station->serve_program(std::move(pipe)); }
          catch (const std::exception &) { /* No thread for it. The program tries again. */ }
        }
      }
    });
    const struct Stop { HANDLE event; ~Stop() { SetEvent(event); } } stop{closing.get()};
    // The local control pipe is distinct from the authenticated network interface.
    auto serve = [&] {
      std::string line;
      while (next_line(line)) {
        Json answer;
        std::lock_guard lock(turn);
        try {
          require(line.size() <= 16384);
          auto request = Json::parse(line);
          const auto &op = request.at("op");
          if (op == "quit") {
            result = quit;
            return false;
          }
          if (op == "gone") break;
          if (op == "watch") {
            watched = true;
            continue;
          }
          if (op == "startup") {
            // Only an installed copy has a service that Windows could start.
            if (installed) start_with_windows(argv[2], request.at("enabled").get<bool>());
            answer = {{"ok",true}};
          } else if (op == "inspect" || op == "enroll") {
            const auto path = request.at("file").get<std::string>();
            const auto file = [&] { const AsUser rights(launcher_token()); return read_invitation(std::u8string(path.begin(), path.end())); }();
            const auto wanted = purpose(&node, file);
            answer = {{"ok",true},{"purpose",wanted}};
            if (op == "enroll") {
              station.reset();
              if (wanted == "rejoin") node.rejoin(file);
              else if (node.activate(file)) answer["active"] = true;
              enroll = !answer.contains("active");
              open_station();
            }
          } else answer = station->local(request);
          if (op == "status" && std::exchange(changed, false)) answer["networkChanged"] = true;
          if (op == "status" && failed) answer["bindFailed"] = true;
        } catch (const std::exception &) {
          answer = {{"ok",false}};
          if (!station) open_station();
        }
        print(answer);
      }
      // Without the launcher this PC stays reachable, but only if the service starts with Windows. A new key that was not
      // confirmed is only in memory and goes with this worker.
      return installed && !enroll && starts_with_windows(argv[2]);
    };
    if (!installed) serve();
    else while (!closes(0)) {
      if (!connected && !meet(INFINITE)) {
        closes(100);
        continue;
      }
      {
        std::lock_guard lock(turn);
        connected = true;
        station->attend(true);
      }
      const bool stay = serve();
      watched = false;
      received.clear();
      {
        std::lock_guard lock(output);
        connected = false;
      }
      control->release();
      if (!stay) break;
      std::lock_guard lock(turn);
      station->attend(false);
    }
    node.retry_privacy();
    return result;
  }
}

int wmain(int argc, wchar_t **argv) try {
  return chubby::run(argc,argv);
} catch (const std::exception &) {
  std::fputs("Could not complete the household operation.\n",stderr);
  return 1;
}
