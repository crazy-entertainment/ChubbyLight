#include "desktop.h"
#include "pointer.h"
#include "preview.h"
#include "windows_session.h"
#include "host_options.h"
#include <algorithm>
#include <fstream>
#include <utility>
#include <wtsapi32.h>

namespace chubby {
  using namespace std::chrono_literals;
  namespace {
    std::filesystem::path config_dir(const std::filesystem::path &program, unsigned slot) {
      return program.parent_path() / "config" / std::to_string(slot);
    }
    const Json denied = {{"ok",false}};

    // Each message replaces the host's whole list of admitted viewers. Without one it ends every stream.
    std::string admit(bool visible) { return (visible ? "CL1 " : "CLW ") + std::to_string(GetTickCount64()); }

    void write(const std::filesystem::path &file, const std::string &value) {
      std::ofstream out;
      out.exceptions(std::ios_base::failbit | std::ios_base::badbit);
      out.open(file, std::ios_base::binary);
      out << value;
      out.close();
    }
  }

  // Only the installed service can follow Windows to the lock screen.
  DesktopHost::Desktop DesktopHost::desktop_state() {
    LPWSTR data = nullptr;
    DWORD size = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION,
                                     WTSSessionInfoEx, &data, &size)) return Desktop::disconnected;
    const auto info = reinterpret_cast<const WTSINFOEXW *>(data);
    auto status = Desktop::disconnected;
    // Before anyone signs in, the sign-in screen is there like on a locked PC.
    if (info && size >= sizeof(*info) && info->Level == 1 && info->Data.WTSInfoExLevel1.SessionState == WTSConnected && system_rights())
      status = Desktop::locked;
    if (info && size >= sizeof(*info) && info->Level == 1 && info->Data.WTSInfoExLevel1.SessionState == WTSActive) {
      const auto flag = info->Data.WTSInfoExLevel1.SessionFlags;
      if (flag == WTS_SESSIONSTATE_LOCK) status = system_rights() ? Desktop::locked : Desktop::waiting;
      if (flag == WTS_SESSIONSTATE_UNLOCK) status = desktop_reachable() ? Desktop::ready : Desktop::waiting;
    }
    WTSFreeMemory(data);
    return status;
  }

  DesktopHost::DesktopHost(Device &node, const Features &installed, std::string bind, Desktop (*available)()) :
      device(node), features(installed), program(installed.engine("Host")), address(std::move(bind)), state(available) {
    if (address.empty() || !program) return;  // Offline there is nothing to share.
    require(address.size() <= 15 && address.find_first_not_of("0123456789.") == address.npos);
    heartbeat = std::jthread([this](std::stop_token stop) {
      std::unique_lock lock(mutex);
      while (!stop.stop_requested()) {
        wake.wait_for(lock, stop, 750ms, [this] { return !closing.empty() || (!host && !leases.empty()); });
        if (stop.stop_requested()) break;
        // The next host needs the ports and screens of the previous one.
        if (auto finished = std::exchange(closing, {}); !finished.empty()) {
          lock.unlock();
          for (const auto &capture : finished) settle(*capture);
          finished.clear();
          lock.lock();
          changing = false;
          wake.notify_all();
        }
        const auto attempt = generation;
        try {
          if (!pending.empty() || !leases.empty()) suspend(state());
          if (!host && leases.empty()) {
            lock.unlock();
            keep_ready(stop);
            lock.lock();
          }
          if (!host && !leases.empty()) {
            if (attempt != generation) continue;
            auto selection = layout;
            lock.unlock();
            start(attempt, stop, selection);
            lock.lock();
          }
          refresh();
          if (host) extend(lock, stop);
        } catch (const Failure &failure) {
          if (!lock.owns_lock()) lock.lock();
          if (attempt != generation) continue;
          give_up(failure);
        } catch (const std::exception &) {
          if (!lock.owns_lock()) lock.lock();
          if (attempt != generation) continue;
          if (layout.feature.empty()) leases.clear();
          else give_up({layout.feature, "failed"});
          retire();
        }
      }
    });
  }

  void DesktopHost::give_up(const Failure &failure) {
    for (auto &[fingerprint, lease] : leases) failures.insert_or_assign(fingerprint, std::pair{std::move(lease), failure});
    leases.clear();
  }

  void DesktopHost::retire(End reason) {
    mouse = keyboard = {};
    if (!host) return;
    for (const auto &output : host->outputs) {
      if (!output.engine) continue;
      try { output.engine->send(reason == End::stopped ? "END\n" : admit(true) + "\n"); }
      catch (const std::exception &) { /* It has already ended. */ }
    }
    // Until the previous screens are back, those the feature made still look like this PC's own.
    if (host->maker) changing = true;
    closing.push_back(std::move(host));
    wake.notify_all();
  }

  DesktopHost::~DesktopHost() {
    heartbeat.request_stop();
    if (heartbeat.joinable()) heartbeat.join();
    disconnect(End::lost);
    for (auto &engine : engines) if (engine.worker) engine.worker->stop();
    // Only then may the screens go that a feature made, which happens with the last capture.
    engines = {};
  }

  std::string DesktopHost::configuration(unsigned slot) const {
    // Sunshine keeps everything of one host in its own folder.
    std::string files;
    for (const auto &[key, name] : {std::pair{"log_path","sunshine.log"}, {"file_state","sunshine_state.json"}, {"credentials_file","sunshine_state.json"},
                                    {"pkey","credentials/cakey.pem"}, {"cert","credentials/cacert.pem"}, {"file_apps","apps.json"}})
      files += std::string(key) + " = " + std::to_string(slot) + "/" + name + "\n";
    return files + "sunshine_name = ChubbyLight\nbind_address = " + address +
      "\nport = " + std::to_string(capture_port(slot, address)) + "\naddress_family = ipv4\nupnp = disabled\n"
      "install_steam_audio_drivers = disabled\ndd_configuration_option = disabled\nsystem_tray = disabled\n"
      "lan_encryption_mode = 2\nwan_encryption_mode = 2\n" + host_config(device.host_options()) +
      // A local media test must never feed its own input or audio back into Windows.
      (loopback(address) ? "mouse = disabled\nkeyboard = disabled\ncontroller = disabled\nstream_audio = disabled\n" : "");
  }

  // Starts the host for a screen unless a suitable one is running. A blank target stands for the main screen.
  void DesktopHost::launch(unsigned slot, const CaptureTarget &target) {
    require(!address.empty() && program);
    auto &engine = engines.at(slot);
    auto screen = target.output.name;
    std::vector<Screen> screens;
    if (!*screen && !(screens = active_screens()).empty()) screen = screens.front().target.output.name;
    const auto card = graphics_card(screen);
    const auto config = configuration(slot);
    if (engine.worker && engine.worker->running() && engine.config == config && engine.card.LowPart == card.LowPart &&
        engine.card.HighPart == card.HighPart) return;
    engine = {};
    const auto dir = config_dir(*program, slot);
    std::filesystem::create_directories(dir);
    const auto &id = device.id();
    const auto uuid = id.substr(0,8) + "-" + id.substr(8,4) + "-" + id.substr(12,4) + "-" +
                      id.substr(16,4) + "-" + id.substr(20,12);
    write(dir / "sunshine_state.json", Json{{"root",{{"uniqueid",uuid},{"named_devices",Json::array()}}}}.dump());
    // The desktop and nothing else: no programs, no commands before or after a stream.
    write(dir / "apps.json", R"({"env":{},"apps":[{"name":"Desktop"}]})");
    write(dir / "sunshine.conf", config);
    engine = {std::make_unique<Worker>(*program, L"config/" + std::to_wstring(slot) + L"/sunshine.conf", Worker::Role::host),
              config, {}, card};
    engine.worker->send({reinterpret_cast<const char *>(&target), sizeof(target)});
  }

  // False if cancelled. The host then keeps getting ready for the next viewer.
  bool DesktopHost::await(unsigned slot, Clock::time_point deadline, const std::function<bool()> &cancelled) {
    auto &engine = engines.at(slot);
    if (!engine.certificate.empty()) return true;
    const auto port = capture_port(slot, address);
    while (!engine.worker->listening(port - 5) || !engine.worker->listening(port + 21)) {
      if (cancelled()) return false;
      if (!engine.worker->running() || Clock::now() >= deadline) {
        engine = {};
        throw std::runtime_error("The host did not start");
      }
      std::this_thread::sleep_for(50ms);
    }
    const auto path = config_dir(*program, slot) / "credentials" / "cacert.pem";
    require(std::filesystem::file_size(path) <= 8192);
    std::ifstream file(path, std::ios::binary);
    engine.certificate.assign(std::istreambuf_iterator<char>(file), {});
    require(!engine.certificate.empty() && !file.bad());
    return true;
  }

  // Nobody is connected. Have the host for the main screen ready, or none at all while sharing is off.
  void DesktopHost::keep_ready(std::stop_token stop) {
    if (address.empty()) return;
    if (!device.hosting()) {
      for (auto &engine : engines) engine = {};
      return;
    }
    if (Clock::now() < next_start) return;
    auto &engine = engines.front();
    if (engine.worker && engine.worker->running() && engine.config == configuration(0) && !engine.certificate.empty()) return;
    // Without a screen the host can't test its encoders. Whoever connects brings one, or gets an answer.
    if (active_screens().empty()) return;
    try {
      launch(0, {});
      await(0, Clock::now() + 30s, [&] {
        std::lock_guard lock(mutex);
        return stop.stop_requested() || !leases.empty();
      });
    } catch (const std::exception &) { next_start = Clock::now() + 30s; }
  }

  // The feature's program answers with the screens it made. They stay until it is told to stop. False if cancelled.
  bool DesktopHost::make_screens(Capture &capture, const Selection &selection, std::vector<MadeScreen> &made,
                                 const std::function<bool()> &cancelled) {
    capture.feature = selection.feature;
    const auto file = features.program(selection.feature);
    if (!file) throw Failure{selection.feature, "missing"};
    capture.maker = std::make_unique<Worker>(*file, L"", Worker::Role::feature);
    {
      // Cancelling the last request can empty leases before the display helper has restored the desktop.
      std::lock_guard lock(mutex);
      changing = true;
    }
    auto &maker = *capture.maker;
    maker.send(Json{{"orders",selection.orders},{"beside",selection.monitors() > 0}}.dump() + "\n");
    for (const auto until = Clock::now() + 30s;;) {
      const bool ended = !maker.running();
      if (const auto line = maker.receive(); !line.empty()) {
        const auto answer = Json::parse(line);
        if (answer.contains("reason")) throw Failure{selection.feature, answer.at("reason").get<std::string>()};
        for (const auto &screen : answer.at("screens"))
          made.push_back({{{screen.at("adapter")[0].get<DWORD>(), screen.at("adapter")[1].get<LONG>()}, screen.at("id").get<UINT>(), {}},
                          screen.at("name").get<std::string>()});
        require(made.size() == selection.orders.size());
        return true;
      }
      if (cancelled()) return false;
      if (ended || Clock::now() >= until) throw Failure{selection.feature, "failed"};
      maker.send("\n");  // It gives up on a silent service.
      std::this_thread::sleep_for(50ms);
    }
  }

  // Wait until the hosts have let go of their screens, then until the previous screens are back. Replace a host that hangs.
  void DesktopHost::settle(Capture &capture) {
    const auto deadline = Clock::now() + 6s;  // A launch may still be testing encoders.
    for (size_t i = 0; i < capture.outputs.size(); ++i) {
      if (!capture.outputs[i].engine) continue;
      auto &worker = engines.at(i).worker;
      bool released = false;
      while (!released && worker && worker->running() && Clock::now() < deadline) {
        try { if (capture.maker) capture.maker->send("\n"); }
        catch (const std::exception &) { /* It has lost its screens and ended. */ }
        const auto message = worker->started_stream();
        released = message == Worker::released;
        if (message.empty()) std::this_thread::sleep_for(20ms);
      }
      if (!released) engines.at(i) = {};
    }
    if (!capture.maker) return;
    capture.maker->stop();
    for (const auto until = Clock::now() + 15s; capture.maker->running() && Clock::now() < until;) std::this_thread::sleep_for(20ms);
    if (!capture.maker->running() && !capture.maker->exit_code()) return;
    // It crashed. Windows returns to its own arrangement as soon as the screens it made are gone. Another request, for none,
    // takes them away. The driver does that too, but not while another program uses it.
    if (const auto file = features.program(capture.feature)) try {
      Worker again(*file, L"", Worker::Role::feature);
      again.send(Json{{"orders",Json::array()},{"beside",false}}.dump() + "\n");
      for (const auto until = Clock::now() + 15s; again.running() && Clock::now() < until;) std::this_thread::sleep_for(20ms);
    } catch (const std::exception &) { /* The driver remains. */ }
  }

  // Disk and process startup may outlast an entire network request. Only publish a ready worker.
  void DesktopHost::bind_output(unsigned slot, Capture::Output &output) {
    output.engine = engines[slot].worker.get();
    output.certificate = engines[slot].certificate;
    // The host may have been running for days. Name the screen before anyone is admitted.
    output.engine->send("CT1 " + hex({reinterpret_cast<const char *>(&output.target), sizeof(output.target)}) + "\n");
  }

  void DesktopHost::start(uint64_t attempt, std::stop_token stop, const Selection &selection) {
    auto cancelled = [&] {
      std::lock_guard lock(mutex);
      if (stop.stop_requested() || attempt != generation) return true;
      if (!visible(state())) end_sessions(End::inactive);
      prune();
      return leases.empty();
    };
    const unsigned count = unsigned(selection.screens.size());
    require(count && count <= capture_slots);
    if (cancelled()) return;
    // If this start is abandoned after a feature changed the screens, they have to be put back like after a stream.
    // No host may still be testing on them by then.
    struct Attempt {
      DesktopHost &desktop;
      std::unique_ptr<Capture> capture = std::make_unique<Capture>();
      ~Attempt() {
        if (!capture || !capture->maker) return;
        for (auto &engine : desktop.engines) if (engine.worker && engine.certificate.empty()) engine = {};
        capture->outputs.clear();
        std::lock_guard lock(desktop.mutex);
        desktop.changing = true;
        desktop.closing.push_back(std::move(capture));
      }
    } running{*this};
    auto &capture = *running.capture;
    std::vector<MadeScreen> made;
    auto busy_with = [this](const char *what) { std::lock_guard lock(mutex); doing = what; };
    if (!selection.orders.empty()) {
      busy_with("screens");
      if (!make_screens(capture, selection, made, cancelled)) return;
    }
    busy_with("host");
    // From here on it makes no difference who made a screen. Each host is bound to exactly one.
    const auto screens = active_screens();
    std::set<std::string> used;
    for (unsigned i = 0; i < count; ++i) {
      const bool monitor = i < selection.monitors();
      auto screen = std::ranges::find_if(screens, [&](const Screen &s) {
        if (monitor) return s.id == selection.screens[i];
        return s.target.output.same_output(made[i - selection.monitors()].target);
      });
      require(screen != screens.end() && screen->target.active() && used.insert(screen->id).second);
      capture.outputs.push_back({selection.screens[i], screen->target, monitor ? screen->title : made[i - selection.monitors()].title});
    }
    auto alive = [&] { if (capture.maker) capture.maker->send("\n"); };
    bool renew = false;
    {
      std::lock_guard lock(mutex);
      renew = std::exchange(fresh, false);
    }
    const auto deadline = Clock::now() + 30s;
    for (unsigned i = 0; i < count; ++i) {
      alive();
      if (renew) engines[i] = {};
      launch(i, capture.outputs[i].target);
    }
    for (unsigned i = 0; i < count; ++i) {
      auto &out = capture.outputs[i];
      if (!await(i, deadline, [&] { alive(); return cancelled(); })) return;
      bind_output(i, out);
    }
    std::lock_guard lock(mutex);
    if (stop.stop_requested() || attempt != generation || leases.empty()) return;
    if (!visible(state())) return end_sessions(End::inactive);
    host = std::move(running.capture);
    changing = false;
    wake.notify_all();
  }

  // A new viewer can ask for another monitor. Only the heartbeat starts workers.
  // The ports and admissions of every picture already playing must stay in place.
  void DesktopHost::extend(std::unique_lock<std::mutex> &lock, std::stop_token stop) {
    auto &outputs = host->outputs;
    std::string id;
    std::bitset<capture_slots> used;
    for (const auto &[_, lease] : leases) {
      for (const auto &key : lease.selection.screens) {
        const auto slot = host->slot(key);
        if (slot < outputs.size()) used.set(slot);
        else id = key;
      }
    }
    if (id.empty()) return;
    unsigned slot = unsigned(outputs.size());
    const bool replacing = slot == capture_slots;
    if (replacing) {
      for (slot = 0; slot < capture_slots; ++slot)
        if (!used.test(slot) && !made_slot(slot)) break;
      if (slot == capture_slots) return;
      outputs[slot] = {};
    }
    const auto attempt = generation;
    const auto needs = [&](const auto &entry) {
      const auto &ids = entry.second.selection.screens;
      return std::ranges::find(ids, id) != ids.end();
    };
    const auto cancelled = [&] {
      return stop.stop_requested() || attempt != generation || !host || std::ranges::none_of(leases, needs);
    };
    auto next = Clock::now() + 500ms;
    const auto screens = available_screens();
    const auto screen = std::ranges::find(screens, id, &Screen::id);
    lock.unlock();
    try {
      require(screen != screens.end() && screen->target.active());
      Capture::Output output{id, screen->target, screen->title};
      if (replacing) engines[slot] = {};
      launch(slot, output.target);
      if (!await(slot, Clock::now() + 30s, [&] {
        const std::lock_guard guard(mutex);
        if (cancelled()) return true;
        if (!visible(state())) suspend(state());
        if (host && Clock::now() >= next) {
          refresh();
          next = Clock::now() + 500ms;
        }
        return cancelled();
      })) { lock.lock(); return; }
      bind_output(slot, output);
      lock.lock();
      if (cancelled()) return;
      if (slot == outputs.size()) outputs.push_back(std::move(output));
      else outputs[slot] = std::move(output);
    } catch (const std::exception &) {
      if (!lock.owns_lock()) lock.lock();
      if (!cancelled()) std::erase_if(leases, needs);
    }
    if (attempt == generation && host) refresh();
  }

  void DesktopHost::prune() {
    std::erase_if(leases, [&](const auto &entry) {
      return entry.second.expires <= Clock::now() || entry.second.epoch != device.stream_epoch(entry.second.peer) ||
             !device.allowed(entry.second.peer);
    });
  }

  // Only the capture process knows when an authenticated viewer reached its video channel. It names that viewer again about once a
  // second while they move the mouse.
  void DesktopHost::collect_starts() {
    for (size_t i = 0; i < host->outputs.size(); ++i) {
      auto &engine = host->outputs[i].engine;
      if (!engine) continue;
      for (;;) {
        auto id = engine->started_stream();
        if (id.empty()) break;
        auto &output = host->outputs[i];
        if (id == Worker::by_processor || id == Worker::by_card) {
          output.encoder = id == Worker::by_card ? "GPU" : "CPU";
          output.next = nullptr;
        } else if (id == Worker::to_processor || id == Worker::to_card) {
          output.next = id == Worker::to_card ? "GPU" : "CPU";
          output.announced = Clock::now();
        }
        const bool typing = (id[1] & 0x80) != 0;
        const bool pointing = (id[0] & 0x80) != 0;
        id[0] &= 0x7f;
        id[1] &= 0x7f;
        if (auto lease = leases.find(id); lease != leases.end()) {
          if (!typing && !pointing) lease->second.started.set(i);
          else if (lease->second.started.test(i)) (typing ? keyboard : mouse) = {lease->second.peer, Clock::now()};
        }
      }
    }
  }

  void DesktopHost::refresh() {
    if (!host) return;
    collect_starts();
    const bool check_targets = visible(state());
    // A feature watches over the screens it made itself and tells us if one is lost.
    bool failed = host->maker && (!host->maker->running() || !host->maker->receive().empty());
    for (size_t i = 0; i < host->outputs.size(); ++i) {
      auto &out = host->outputs[i];
      if (!out.engine || (out.engine->running() && (!check_targets || out.target.active()))) continue;
      if (made_slot(i)) { failed = true; break; }
      std::erase_if(leases, [&](const auto &entry) {
        const auto &ids = entry.second.selection.screens;
        return std::ranges::find(ids, out.id) != ids.end();
      });
      out = {};
    }
    if (failed) {
      leases.clear();
      return retire();
    }
    prune();
    if (host->maker && !leases.empty()) {
      try { host->maker->send("\n"); }
      catch (const std::exception &) {
        leases.clear();
        return retire();
      }
    }
    for (const auto &out : host->outputs) {
      if (!out.engine) continue;
      auto line = admit(check_targets);
      for (const auto &[fingerprint, lease] : leases) {
        const auto &selected = lease.selection.screens;
        if (std::ranges::find(selected, out.id) == selected.end()) continue;
        line += " " + fingerprint;
      }
      out.engine->send(line + "\n");
    }
    if (leases.empty()) retire();
  }

  void DesktopHost::locked() {
    std::lock_guard lock(mutex);
    if (!system_rights()) suspend(Desktop::waiting);
  }

  void DesktopHost::suspend(Desktop status) {
    if (visible(status)) return;
    if (status == Desktop::disconnected || !host) return end_sessions(End::inactive);
    pending.clear();
    admitted.clear();
    device.dismiss_prompts();
    // A request still starting or waiting for consent must not cross a lock.
    collect_starts();
    for (auto it = leases.begin(); it != leases.end();) {
      if (it->second.started.count() == it->second.selection.screens.size()) ++it;
      else interrupted.insert(leases.extract(it++));
    }
    if (leases.empty()) end_sessions(End::inactive);
  }

  void DesktopHost::disconnect(End reason) {
    std::lock_guard lock(mutex);
    end_sessions(reason);
  }

  void DesktopHost::farewell(bool leaving) {
    std::lock_guard lock(mutex);
    goodbye = leaving;
    if (leaving) end_sessions(End::stopped);
  }

  bool DesktopHost::watched_by(const std::string &peer) {
    std::lock_guard lock(mutex);
    return host && std::ranges::any_of(leases, [&](const auto &entry) { return entry.second.peer == peer; });
  }

  // Two PCs can watch each other quite usefully. Only the same pair of screens makes a mirror.
  std::wstring DesktopHost::shared_screen(const std::string &peer, const std::string &certificate) {
    std::lock_guard lock(mutex);
    if (!host || leases.size() != 1) return {};
    const auto &[id, lease] = *leases.begin();
    if (lease.peer != peer || (!certificate.empty() && certificate != id) || lease.expires <= Clock::now() ||
        lease.selection.screens.size() != 1 || !lease.selection.feature.empty()) return {};
    const auto slot = host->slot(lease.selection.screens.front());
    if (slot == host->outputs.size() || (certificate.empty() && !lease.started.test(slot))) return {};
    return host->outputs[slot].target.output.name;
  }

  Json DesktopHost::audience() {
    auto watching = Json::array(), screens = Json::array();
    std::lock_guard lock(mutex);
    if (host) {
      collect_starts();
      for (const auto &[fingerprint, lease] : leases)
        if (lease.started.any() && std::ranges::find(watching, Json(lease.peer)) == watching.end()) watching.push_back(lease.peer);
      // Nobody sits in front of a screen that a feature made.
      for (size_t i = 0; i < host->outputs.size(); ++i)
        if (!made_slot(i) && std::ranges::any_of(leases, [i](const auto &entry) { return entry.second.started.test(i); }))
          screens.push_back(std::filesystem::path(host->outputs[i].target.output.name).string());
    }
    return {{"watching",watching},{"control",mouse.peer},{"moving",mouse.recent() && !mouse.peer.empty()},
            {"typing",keyboard.recent() ? keyboard.peer : ""},{"screens",screens}};
  }

  void DesktopHost::local_activity(std::string_view events) {
    std::lock_guard lock(mutex);
    for (char event : events) (event == 'm' ? mouse : keyboard) = {"",Clock::now()};
  }

  Json DesktopHost::activity(const std::string &viewer, const std::string &fingerprint, const std::string &here) {
    std::lock_guard lock(mutex);
    const auto it = leases.find(fingerprint);
    if (goodbye || !host || it == leases.end() || it->second.peer != viewer || it->second.expires <= Clock::now() ||
        it->second.epoch != device.stream_epoch(viewer) || !device.allowed(viewer) || !features.shows_watchers() ||
        device.stopped("Shared control") || !interactive()) return denied;
    collect_starts();
    const auto &lease = it->second;
    if (lease.started.none()) return denied;
    Json answer = {{"ok",true}};
    auto label = [&](const Activity &source) -> std::string {
      if (!source.recent() || source.peer == viewer) return {};
      if (source.peer.empty()) return here;
      if (std::ranges::none_of(leases, [&](const auto &entry) { return entry.second.peer == source.peer && entry.second.started.any(); })) return {};
      const auto members = device.members();
      auto person = members.find(source.peer);
      return person == members.end() ? "" : person->second;
    };
    if (const auto by = label(keyboard); !by.empty()) answer["typingBy"] = by;
    CURSORINFO cursor{sizeof(cursor)};
    if (const auto by = label(mouse); !by.empty() && GetCursorInfo(&cursor) && cursor.flags == CURSOR_SHOWING) {
      for (size_t i = 0; i < lease.selection.screens.size(); ++i) {
        const size_t slot = host->slot(lease.selection.screens[i]);
        if (slot >= host->outputs.size() || !lease.started.test(slot)) continue;
        if (auto at = pointer_on(host->outputs[slot].target.output.name)) {
          answer["mouseBy"] = by;
          answer["at"] = {at->first,at->second};
          answer["picture"] = i;
          break;
        }
      }
    }
    return answer;
  }

  void DesktopHost::end_sessions(End reason) {
    // The worker can exit before the viewer renews. Keep the reason until its authenticated close.
    if (reason == End::inactive) interrupted.merge(leases);
    ++generation;
    pending.clear();
    admitted.clear();
    device.dismiss_prompts();
    leases.clear();
    retire(reason);
  }

  void DesktopHost::set_rule(const std::string &peer, const std::string &mode, std::string_view password) {
    std::lock_guard lock(mutex);
    device.set_rule(peer, mode, password);
    invalidate(peer);
  }

  void DesktopHost::invalidate(const std::string &peer) {
    auto affected = [&](const auto &entry) {
      return peer.empty() ? device.rule(entry.second.peer) == "default" : peer == entry.second.peer;
    };
    std::erase_if(pending, [&](const auto &entry) {
      if (!affected(entry)) return false;
      device.answer({entry.second.peer, entry.first, "open"}, false);
      return true;
    });
    std::erase_if(leases, affected);
    std::erase_if(admitted, affected);
    refresh();
  }

  Json DesktopHost::wanted_feature(const std::string &peer, const std::string &certificate) {
    std::lock_guard lock(mutex);
    const auto it = pending.find(certificate);
    if (it == pending.end() || it->second.peer != peer || it->second.selection.orders.empty()) return Json::object();
    return {{"feature",it->second.selection.feature},{"beside",it->second.selection.monitors() > 0}};
  }

  void DesktopHost::check() {
    std::lock_guard lock(mutex);
    refresh();
  }

  size_t DesktopHost::viewers() {
    std::lock_guard lock(mutex);
    return leases.size();
  }

  Json DesktopHost::handle(EVP_PKEY *peer, const Json &request) {
    const auto &op = request.at("op");
    if (op == "preview" || op == "sync") return offer(peer, request, op == "preview");
    if (op == "open" || op == "poll" || op == "renew" || op == "close") return session(peer, request);
    return device.handle(peer, request);
  }

  // Windows names the screens it sees, including the ones Remote made. Keep the IDs that
  // viewers already use for those displays, and never offer their driver IDs a second time.
  std::vector<Screen> DesktopHost::available_screens() const {
    auto screens = active_screens();
    if (leases.empty() || layout.orders.empty()) return screens;
    if (!host) return {};
    for (size_t i = layout.monitors(); i < layout.screens.size(); ++i) {
      const auto &made = host->outputs.at(i);
      auto screen = std::ranges::find_if(screens, [&](const Screen &s) { return s.target.output.same_output(made.target.output); });
      if (screen == screens.end()) return {};
      screen->id = made.id;
      screen->title = made.title;
    }
    return screens;
  }

  // Which screens another PC could watch right now, and small pictures of them if it asks.
  Json DesktopHost::offer(EVP_PKEY *peer, const Json &request, bool preview) {
    // "screen" asks for one large picture, just before a stream opens from it.
    const bool opening = preview && request.contains("screen");
    if (preview && (request.size() != (opening ? 3u : 2u) || !request.contains("all") || !request.at("all").is_boolean())) return denied;
    auto reply = preview ? denied : device.handle(peer, request);
    if (!program || (!preview && reply.at("ok") != true)) return reply;
    const auto id = device_id(peer);
    std::lock_guard lock(mutex);
    // A locked PC can be controlled, but its launcher shows no preview of the lock screen.
    if (!device.allowed(id) || (preview ? !interactive() : !visible(state()))) return reply;
    const bool sharing = !leases.empty();
    const auto epoch = device.preview_epoch(id);
    const bool blur = device.preview_mode() == "blur";
    const auto still_allowed = [&] {
      return interactive() && device.preview_epoch(id) == epoch && (blur || device.preview_mode() == "normal");
    };
    const bool pictures = epoch && !address.empty() && !loopback(address);
    if (preview) {
      if (!pictures) return denied;
      const auto now = Clock::now();
      std::erase_if(preview_after, [now](const auto &entry) { return entry.second <= now; });
      const auto size = opening ? PreviewSize::opening : request.at("all").get<bool>() ? PreviewSize::monitors : PreviewSize::tile;
      if (!preview_after.emplace(std::pair{id, size}, now + 2s).second) return denied;
    }
    if (changing || (sharing && !layout.orders.empty() && !host)) {
      if (!preview) reply["screensChanging"] = true;
      return reply;
    }
    const auto active = available_screens();
    if (opening) {
      const auto wanted = request.at("screen").get<std::string>();
      const auto screen = std::ranges::find(active, wanted, &Screen::id);
      if (screen == active.end()) return denied;
      auto image = capture_preview(screen->target, blur ? PreviewSize::blurred : PreviewSize::opening, 1);
      if (image.is_null() || !still_allowed()) return denied;
      return {{"ok",true},{"images",{{wanted,std::move(image)}}}};
    }
    auto screens = Json::array();
    for (const auto &screen : active) screens.push_back({{"id",screen.id},{"name",screen.title}});
    if (preview) {
      if (screens.empty()) return denied;
      const bool all = request.at("all").get<bool>();
      const size_t count = all ? screens.size() : 1;
      auto images = Json::object();
      for (size_t i = 0; i < count; ++i) {
        if (!still_allowed()) return denied;
        const auto &target = active[i].target;
        auto image = capture_preview(target, blur ? PreviewSize::blurred : all ? PreviewSize::monitors : PreviewSize::tile, count);
        if (!image.is_null()) images[screens.at(i).at("id").get<std::string>()] = std::move(image);
      }
      if (!still_allowed()) return denied;
      return {{"ok",true},{"images",std::move(images)}};
    }
    if (device.allowed(id) && visible(state())) {
      if (interactive() && pictures) reply["canPreview"] = true;
      if (blur && pictures) reply["blurred"] = true;
      reply["screens"] = std::move(screens);
      reply["sharing"] = sharing;
      if (!sharing) reply["screenMaker"] = features.screen_maker();
    }
    return reply;
  }

  // "Which screens do I send?" Nothing means the main screen, "screen" one monitor, "screens" a list of them. An entry can
  // also be an order for a feature that makes a screen. Orders come last. Nothing at all if the request is malformed.
  std::optional<DesktopHost::Selection> DesktopHost::read_selection(const Json &request, const std::string &fingerprint) {
    const auto &op = request.at("op");
    Selection wanted;
    size_t fields = 2 + (op == "poll" && request.contains("credential"));
    if (op == "open") {
      if (request.contains("again")) {
        if (request.at("again") != true) return {};
        ++fields;
      }
      auto list = Json::array();
      if (request.contains("screen")) list.push_back(request.at("screen"));
      else if (request.contains("screens")) list = request.at("screens");
      fields += request.contains("screen") || request.contains("screens");  // Never both.
      if (request.contains("shown")) {
        wanted.shown = request.at("shown").get<std::string>();
        ++fields;
      }
      if (!list.is_array() || list.size() > capture_slots || (list.empty() && request.contains("screens"))) return {};
      for (const auto &entry : list) {
        if (entry.is_object()) {
          const auto feature = entry.at("feature").get<std::string>();
          if (feature.empty() || feature.size() > 40 || entry.size() > 8 || (!wanted.feature.empty() && feature != wanted.feature)) return {};
          wanted.feature = feature;
          wanted.screens.push_back(digest("made-" + fingerprint + "-" + std::to_string(wanted.orders.size())));
          wanted.orders.push_back(entry);
          continue;
        }
        const auto id = entry.get<std::string>();
        if (!valid_id(id) || !wanted.orders.empty() || std::ranges::find(wanted.screens, id) != wanted.screens.end()) return {};
        wanted.screens.push_back(id);
      }
    }
    if (request.size() != fields || !valid_id(fingerprint)) return {};
    return wanted;
  }

  Json DesktopHost::unavailable(const Failure &failure) {
    return {{"ok",false},{"feature",failure.feature},{"reason",failure.reason}};
  }

  // Opens a session for one viewer, answers it until the host is ready, then keeps the session alive.
  Json DesktopHost::session(EVP_PKEY *peer, const Json &request) {
    const auto &op = request.at("op");
    const auto id = device_id(peer);
    const auto fingerprint = request.at("certificate").get<std::string>();
    std::optional<std::string_view> credential;
    if (op == "poll" && request.contains("credential")) {
      credential = request.at("credential").get_ref<const std::string &>();
      if (credential->empty() || credential->size() > 3072) return denied;
    }
    auto wanted = read_selection(request, fingerprint);
    if (!wanted) return denied;
    auto &selection = *wanted;
    auto &selected = selection.screens;
    // The previous attempt failed before its first picture.
    const bool again = op == "open" && request.contains("again");

    std::unique_lock lock(mutex);
    if (goodbye) return {{"ok",false},{"shuttingDown",true}};
    // Screens that are about to change can't be chosen. A session that only uses screens it orders doesn't need them
    // and starts as soon as the previous ones are gone.
    const bool needs_screens = selection.monitors() || selection.orders.empty();
    // Meanwhile the PC answers nobody else, so it only waits for someone who may see them.
    if (op == "open" && needs_screens && changing && !(device.stream_epoch(id) && device.allowed(id))) return denied;
    if (op == "open" && needs_screens && !wake.wait_for(lock, 4s, [this] { return !changing; }))
      return {{"ok",false},{"screensChanging",true}};
    const SessionRequest attempt{id, fingerprint, "open"};
    auto it = leases.find(fingerprint);
    if (it != leases.end() && it->second.peer != id) return denied;
    std::erase_if(pending, [](const auto &entry) { return entry.second.expires <= Clock::now(); });
    std::erase_if(failures, [](const auto &entry) { return entry.second.first.expires <= Clock::now(); });
    auto waiting = pending.find(fingerprint);
    if (waiting != pending.end() && waiting->second.peer != id) return denied;
    if (op == "close") {
      pending.erase(fingerprint);
      device.answer(attempt, false);
      leases.erase(fingerprint);
      refresh();
      auto stopped = interrupted.find(fingerprint);
      if (stopped != interrupted.end() && stopped->second.peer == id) {
        const auto lease = stopped->second;
        interrupted.erase(stopped);
        if (lease.expires > Clock::now() && lease.epoch == device.stream_epoch(id) && device.allowed(id))
          return {{"ok",true},{"desktopInactive",true}};
      }
      return {{"ok",true}};
    }
    const auto epoch = device.stream_epoch(id);
    if (!epoch || !device.allowed(id) ||
        (it != leases.end() && it->second.epoch != epoch) ||
        (waiting != pending.end() && waiting->second.epoch != epoch)) return denied;
    if (!program) return unavailable({"Host", "missing"});
    if (op == "open" && it != leases.end()) return denied;
    if (const auto failed = failures.find(fingerprint); failed != failures.end() && failed->second.first.peer == id) {
      const auto reason = failed->second.second;
      failures.erase(failed);
      return unavailable(reason);
    }
    // A PC asks once at a time. After a crash or lost connection its new request replaces the abandoned one.
    if (op == "open" && waiting == pending.end())
      std::erase_if(pending, [&](const auto &entry) {
        return entry.second.peer == id && (device.answer({id, entry.first, "open"}, false), true);
      });
    const auto desktop = state();
    if (!visible(desktop)) {
      const bool continuing = op == "renew" && it != leases.end();
      suspend(desktop);
      if (!continuing || !host || !leases.contains(fingerprint)) return {{"ok",false},{"desktopInactive",true}};
    }
    // The features were chosen for the whole Hive in Setup. A PC without one never carries out a request that needs it.
    // Each viewer can request one screen, or name the installed feature that displays several.
    if (selected.size() > 1 && selection.shown.empty()) return denied;
    if (!selection.shown.empty() && (!features.find(selection.shown) || features.program(selection.shown))) return unavailable({selection.shown, "missing"});
    if (!selection.orders.empty()) {
      // A test on one PC must never change its screens.
      if (selection.feature != features.screen_maker() || !features.program(selection.feature) || loopback(address))
        return unavailable({selection.feature, "missing"});
    }
    if (it != leases.end()) selection = it->second.selection;
    else if (waiting != pending.end()) selection = waiting->second.selection;
    if (it == leases.end()) {
      // A poll after a stop or rule change cannot start another session.
      if (leases.size() >= 16 || op == "renew" || (op == "poll" && waiting == pending.end()) ||
          (op == "open" && (waiting != pending.end() || pending.size() >= 128))) return denied;
      // Pin a quick launch before a prompt can outlive a primary monitor change.
      if (op == "open" && selected.empty() && visible(state())) {
        const auto screens = available_screens();
        if (screens.empty()) return {{"ok",false},{"screenMissing",true}};
        selected.push_back(screens.front().id);
      }
      if (again) {
        const auto before = admitted.find(id);
        if (before == admitted.end() || before->second.expires <= Clock::now() || before->second.epoch != epoch ||
            !before->second.selection.same(selection)) return denied;
        admitted.erase(before);
      }
      auto access = again ? Json{{"ok",true}} : device.authorize(attempt, credential);
      if (access.contains("challenge")) {
        // A password can be entered on the other PC. Approval and a one-time PIN need someone at this one.
        if (!(interactive() && attended) && (access.at("challenge") != "password" || !visible(state()))) {
          suspend(state());
          return {{"ok",false},{"desktopInactive",true}};
        }
        pending.try_emplace(fingerprint, Lease{id, Clock::now() + 120s, epoch, selection});
        return access;
      }
      pending.erase(fingerprint);
      if (access.at("ok") != true) return access;
      if (!again) admitted.insert_or_assign(id, Lease{id, Clock::now() + 90s, epoch, selection});
    } else if (it->second.expires <= Clock::now() || credential) {
      refresh();
      return denied;
    }
    if (op != "renew" && !visible(state())) {
      suspend(state());
      return {{"ok",false},{"desktopInactive",true}};
    }
    if (!host && op == "renew") return denied;
    if (leases.empty()) {
      if (selected.empty()) return denied;
      if (selection.monitors()) {
        const auto screens = active_screens();
        for (size_t i = 0; i < selection.monitors(); ++i)
          if (std::ranges::find(screens, selected[i], &Screen::id) == screens.end())
            return {{"ok",false},{"screenMissing",true}};
      }
      layout = selection;
      fresh = again;
      doing.clear();
      ++generation;
    } else if (it == leases.end()) {
      const Json busy = {{"ok",false},{"layoutBusy",true}};
      if (!selection.orders.empty()) {
        // Whoever orders the same screens later joins those that are already there.
        if (selection.monitors() || layout.monitors() || selection.feature != layout.feature || selected.size() > layout.screens.size()) return busy;
        std::copy_n(layout.screens.begin(), selected.size(), selected.begin());
      }
      if (selected.empty()) return denied;
      if (selection.orders.empty()) {
        const auto screens = available_screens();
        for (const auto &key : selected)
          if (std::ranges::find(screens, key, &Screen::id) == screens.end())
            return {{"ok",false},{"screenMissing",true}};
        std::set<std::string> used(selected.begin(), selected.end());
        for (const auto &[_, lease] : leases) used.insert(lease.selection.screens.begin(), lease.selection.screens.end());
        used.insert(layout.screens.begin() + layout.monitors(), layout.screens.end());
        if (used.size() > capture_slots) return busy;
      }
    }
    std::erase_if(interrupted, [](const auto &entry) { return entry.second.expires <= Clock::now(); });
    interrupted.erase(fingerprint);
    if (it == leases.end()) leases.emplace(fingerprint, Lease{id, Clock::now() + 15s, epoch, selection});
    else it->second.expires = Clock::now() + 15s;
    if (!host) {
      wake.notify_all();
      return {{"ok",true},{"ready",false},{"doing",doing}};
    }
    refresh();
    if (!host || !leases.contains(fingerprint)) return denied;
    auto slot = [&](const std::string &screen) { return host->slot(screen); };
    if (std::ranges::any_of(selected, [&](const auto &key) { return slot(key) == host->outputs.size(); })) {
      if (op == "renew") return denied;
      return {{"ok",true},{"ready",false},{"doing","host"}};
    }
    if (op == "renew") {
      Json answer = {{"ok",true},{"game",pointer_captured()}};
      if (features.shows_watchers() && !device.stopped("Shared control")) answer["activity"] = true;
      const auto &first = host->outputs.at(slot(selected.front()));
      if (first.encoder) answer["encoder"] = first.encoder;
      if (first.next && Clock::now() - first.announced < 5s) answer["switching"] = first.next;
      if (!selection.shown.empty()) {
        // Where each of its screens is right now. Someone may move the monitors around meanwhile.
        const auto now = active_screens();
        for (const auto &screen : selected) {
          const auto &output = host->outputs.at(slot(screen)).target.output;
          const auto found = std::ranges::find_if(now, [&](const Screen &s) { return s.target.output.same_output(output); });
          const auto area = found == now.end() ? RECT{} : found->area;
          answer["areas"].push_back({area.left,area.top,area.right,area.bottom});
        }
      }
      // When a game lets go of the pointer, that of the viewer goes on from here.
      else if (const auto at = pointer_on(host->outputs.at(slot(selected.front())).target.output.name)) answer["pointer"] = {at->first,at->second};
      return answer;
    }
    auto descriptor = [&](const std::string &screen) {
      return Json{{"screen",screen},{"slot",slot(screen)},{"certificate",host->outputs.at(slot(screen)).certificate}};
    };
    auto reply = Json{{"ok",true},{"ready",true}};
    if (selected.size() > 1) {
      for (const auto &screen : selected) reply["outputs"].push_back(descriptor(screen));
      return reply;
    }
    reply.update(descriptor(selected.front()));
    return reply;
  }
}
