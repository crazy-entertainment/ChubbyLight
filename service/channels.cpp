#include "channels.h"
#include "windows_session.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <vector>

namespace chubby {
  namespace fs = std::filesystem;
  constexpr size_t shown_entries = 50;

  Channels::Channels(Device &owner, const Features &installed, const fs::path &folder) :
    device(owner), features(installed), directory(folder), diary(folder / "activity.log") {
    std::ifstream in(diary, std::ios::ate);
    if (in.tellg() > 200'000) in.seekg(-200'000, std::ios::end);  // The last ones are enough. Half a line is left out.
    else in.seekg(0);
    for (std::string line; std::getline(in, line);) {
      auto entry = Json::parse(line, nullptr, false);
      if (entry.is_discarded()) continue;
      keep(std::move(entry));
    }
  }

  // The last ones of each feature. One that has much to tell pushes out nothing of another.
  void Channels::keep(Json entry) {
    const auto feature = entry.value("feature", std::string{});
    const auto same = [&](const Json &other) { return other.value("feature", std::string{}) == feature; };
    if (size_t(std::ranges::count_if(entries, same)) >= shown_entries) entries.erase(std::ranges::find_if(entries, same));
    entries.push_back(std::move(entry));
  }

  void Channels::write_down(const std::string &feature, const std::string &peer, const std::string &text,
                            const std::string &action, const std::string &summary) {
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto names = device.members();
    const auto name = names.find(peer);
    Json entry = {{"time",now},{"feature",feature},{"peer",peer},{"name",name == names.end() ? "" : name->second},{"text",text}};
    // Keep each notification title with its own audit record, even after the worker exits.
    if (!action.empty()) {
      entry["action"] = action;
      if (!summary.empty()) entry["summary"] = summary;
    }
    const auto line = entry.dump() + "\n";
    // Thousands of ordinary entries. More would only push out the older ones, and that is what someone with something to hide
    // would want.
    if (now - hour > 3'600'000) {
      hour = now;
      written.clear();
    }
    require((written[feature] += line.size()) <= 2'000'000);
    std::error_code error;
    if (fs::file_size(diary, error) > 20'000'000 && !error) fs::rename(diary, fs::path(diary) += ".old", error);
    require(bool(std::ofstream(diary, std::ios::app) << line << std::flush));
    keep(std::move(entry));
  }

  // Everything it says comes from a program with the user's rights, so it can be anything.
  void Channels::listen(Program &program, const std::string &feature, const std::string &peer, std::stop_token stop) {
    try {
      for (std::string line; !stop.stop_requested() && !(line = program.worker.receive(true)).empty();) {
        const auto told = parse_record(line);
        if (told.contains("did")) {
          // Never cut it here. Half a character would be no text any more, and the launcher couldn't be told about it.
          const auto &text = told.at("did").get_ref<const std::string &>();
          require(text.size() <= 8192);
          const auto action = told.value("action", ""), summary = told.value("summary", "");
          require(action.size() <= 32 && summary.size() <= 288);
          {
            std::lock_guard lock(mutex);
            write_down(feature, peer, text, action, summary);
            program.action = action;
            program.summary = summary;
            program.last_action = std::chrono::steady_clock::now();
          }
          program.worker.send("{\"noted\":true}\n");  // It waits for this before it does it.
        } else {
          const auto &tasks = told.at("tasks");
          require(tasks.is_array() && tasks.size() <= 20 && std::ranges::all_of(tasks, [](const auto &task) {
            return task.is_string() && task.template get_ref<const std::string &>().size() <= 1000;
          }));
          std::lock_guard lock(mutex);
          program.tasks = tasks;
        }
      }
    } catch (const std::exception &) { /* It makes no sense, or doesn't listen. */ }
    program.worker.end();
  }

  Channels::Program::~Program() {
    worker.end();
    reader.request_stop();
    // Something it started could still hold the other end of the pipe.
    while (reader.joinable() && WaitForSingleObject(reader.native_handle(), 10) == WAIT_TIMEOUT) CancelSynchronousIo(reader.native_handle());
  }

  Reply Channels::open(const std::string &peer, const Json &request, bool watches) {
    const auto refuse = [](const char *reason) -> Reply { return Json{{"ok",false},{"reason",reason}}; };
    if (request.size() != 2 || !device.member(peer)) return Json{{"ok",false}};
    const auto &feature = request.at("feature").get_ref<const std::string &>();
    const auto file = features.program(feature);
    if (!file) return refuse("missing");
    if (device.stopped(feature)) return refuse("stopped");
    std::unique_ptr<Program> ended;  // Closing it may take a moment, and its thread may still want the lock.
    std::lock_guard lock(mutex);
    if (watches) watchers[peer] = std::chrono::steady_clock::now();
    if (!allowed(peer, feature)) return refuse("permission");
    unsigned mask = 0;
    if (features.filters_inbox(feature)) {
      mask = device.receive_mask(feature, peer);
      if (!mask) return refuse("permission");
    }
    // At the sign-in screen, or while another Windows user is here, there is nobody whose rights it could have.
    auto user = user_token();
    if (!theirs(directory) || (!user && system_rights())) return refuse("nobody");
    if (!user) user = own_token();
    auto &program = programs[{feature, peer}];
    if (!program || !program->worker.running()) {
      ended = std::move(program);
      program = std::make_unique<Program>(*file, mask);
      program->reader = std::jthread([this, &program=*program, feature, peer](std::stop_token stop) { listen(program, feature, peer, stop); });
    }
    // Nobody can guess this name, and only this user gets in.
    const auto name = "Channel." + random_secret();
    auto pipe = LocalPipe::create({name.begin(), name.end()}, user_id(user.get()));
    require(pipe != nullptr);
    try {
      program->worker.send(Json{{"channel",name},{"peer",peer}}.dump() + "\n");
      if (features.accompanies(feature)) tell_watched(*program, watches);
    }
    catch (const std::exception &) {
      program->worker.end();
      throw;
    }
    return {{{"ok",true}}, pipe->take()};
  }

  bool Channels::allowed(const std::string &peer, const std::string &feature) const {
    if (features.for_everyone(feature)) return device.may_use(peer, feature, true);
    if (!features.accompanies(feature)) return device.may_use(peer, feature);
    const auto seen = watchers.find(peer);
    if (!device.may_use(peer, feature, true) || !device.allowed(peer) || seen == watchers.end()) return false;
    const auto program = programs.find({feature, peer});
    const bool working = program != programs.end() && program->second && !program->second->tasks.empty();
    // The largest copy should be through by then. Without an end the other PC could stay for good.
    return std::chrono::steady_clock::now() - seen->second < (working ? std::chrono::minutes(12 * 60) : std::chrono::minutes(10));
  }

  void Channels::tell_watched(Program &program, bool watched) {
    if (std::exchange(program.watched, watched) != watched) program.worker.send(Json{{"watched",watched}}.dump() + "\n");
  }

  void Channels::watched_by(const std::set<std::string> &peers) {
    std::lock_guard lock(mutex);
    for (const auto &peer : peers) watchers[peer] = std::chrono::steady_clock::now();
    for (const auto &[key, program] : programs) {
      if (!program || !features.accompanies(key.first)) continue;
      try { tell_watched(*program, peers.contains(key.second)); }
      catch (const std::exception &) { program->worker.end(); }
    }
  }

  std::string Channels::audience(const Json &now) {
    std::string local;
    const bool shown = !now.at("watching").empty() && theirs(directory);
    std::lock_guard lock(mutex);
    for (const auto &[feature, file] : features.usable()) {
      if (!features.shows_watchers(feature)) continue;
      auto &[told, display] = displays[feature];
      if (!shown || device.stopped(feature)) display.reset();
      // One that ended by itself gets another try when something changes, not all the time.
      else if (!display || told != now) try {
        if (!display || !display->running()) display = std::make_unique<Worker>(file, L"--watched", Worker::Role::display);
        display->send(now.dump() + "\n");
        told = now;
      } catch (const std::exception &) { display.reset(); /* Nobody is signed in, so nobody would see it. */ }
      if (display) try {
        for (auto line = display->receive(); !line.empty(); line = display->receive())
          if (line == "mouse" || line == "keyboard") local += line.front();
      } catch (const std::exception &) { display.reset(); }
    }
    return local;
  }

  void Channels::watching(const Json &now) {
    std::lock_guard lock(mutex);
    streams = now;
    tell_companions();
  }

  void Channels::tell_companions() {
    for (const auto &[feature, file] : features.usable()) {
      if (!features.accompanies(feature) || device.stopped(feature)) continue;
      auto &companion = companions[feature];
      if (companion && !companion->running()) companion.reset();
      auto wanted = Json::array();
      for (const auto &stream : streams) if (device.may_use(stream.at("peer"), feature, true)) wanted.push_back(stream);
      if (!companion && wanted.empty()) continue;
      try {
        if (!companion) companion = std::make_unique<Worker>(file, L"--companion", Worker::Role::companion);
        companion->send(Json{{"self",device.id()},{"watching",wanted}}.dump() + "\n");
      } catch (const std::exception &) { companion.reset(); /* The stream works without it. */ }
    }
  }

  void Channels::check() {
    std::vector<std::unique_ptr<Program>> ended;  // Closing them may take a moment. Nobody has to wait for that.
    const bool mine = theirs(directory);
    std::lock_guard lock(mutex);
    std::erase_if(programs, [&](auto &item) {
      auto &[key, program] = item;
      if (program && program->worker.running() && mine && allowed(key.second, key.first)) return false;
      if (program) program->worker.end();
      ended.push_back(std::move(program));
      return true;
    });
    std::erase_if(companions, [&](const auto &item) { return !item.second || !item.second->running() || device.stopped(item.first); });
  }

  void Channels::set_receive(const std::string &feature, const std::string &peer, unsigned mask) {
    require(features.program(feature) && features.filters_inbox(feature) && mask <= 3);
    std::vector<std::unique_ptr<Program>> ended;
    std::lock_guard lock(mutex);
    // Revoke open pipes before saving. New guests cannot start with the previous permissions.
    for (auto &[key, program] : programs) {
      if (!program || key.first != feature || (!peer.empty() && key.second != peer)) continue;
      program->worker.end();
      ended.push_back(std::move(program));
    }
    device.set_receive(feature, peer, mask);
  }

  void Channels::allow(const std::string &peer, const std::string &feature, bool enabled) {
    require(features.program(feature));
    const Apply apply{*this, feature, !enabled};
    device.allow(peer, feature, enabled);
  }

  void Channels::stop(const std::string &feature, bool enabled) {
    require(features.program(feature));
    const Apply apply{*this, feature, enabled};
    device.stop(feature, enabled);
  }

  // Whatever became of a decision of the user, also if it couldn't be saved.
  Channels::Apply::~Apply() {
    channels.check();
    std::lock_guard lock(channels.mutex);
    // A companion keeps a conversation with each PC. A new one only begins those that are still wanted.
    if (channels.companions.contains(feature) && less) channels.companions[feature].reset();
    channels.tell_companions();
  }

  bool Channels::busy() {
    std::lock_guard lock(mutex);
    return std::ranges::any_of(programs, [](const auto &entry) { return entry.second && !entry.second->tasks.empty(); });
  }

  Json Channels::status() {
    check();
    auto working = Json::array();
    std::lock_guard lock(mutex);
    for (const auto &[key, program] : programs) {
      if (!program) continue;
      Json work = {{"feature",key.first},{"peer",key.second},{"tasks",program->tasks}};
      // The worker stays connected between calls. Don't describe an idle worker by its last task.
      if (!program->action.empty() && (!program->tasks.empty() ||
          std::chrono::steady_clock::now() - program->last_action < std::chrono::seconds(8))) {
        work["action"] = program->action;
        work["summary"] = program->summary;
      }
      working.push_back(std::move(work));
    }
    return {{"permissions",device.permissions()},{"working",working},{"entries",entries}};
  }
}
