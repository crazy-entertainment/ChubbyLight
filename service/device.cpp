#include "device.h"
#include "host_options.h"
#include <algorithm>
#include <windows.h>
#include <winevt.h>

namespace chubby {
  namespace {
    int64_t now_seconds() {
      return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    }

    // The Windows start event survives sign-out, clock changes and service restarts.
    uint64_t boot_record() {
      using Event = std::unique_ptr<void, decltype(&EvtClose)>;
      Event query(EvtQuery(nullptr, L"System",
        L"*[System[Provider[@Name='Microsoft-Windows-Kernel-General'] and EventID=12]]",
        EvtQueryChannelPath | EvtQueryReverseDirection), EvtClose);
      EVT_HANDLE handle = nullptr;
      DWORD count = 0;
      if (!query || !EvtNext(query.get(), 1, &handle, 1000, 0, &count)) return 0;
      Event event(handle, EvtClose);
      LPCWSTR path = L"Event/System/EventRecordID";
      Event context(EvtCreateRenderContext(1, &path, EvtRenderContextValues), EvtClose);
      EVT_VARIANT value{};
      DWORD used = 0;
      if (!context || !EvtRender(context.get(), event.get(), EvtRenderEventValues, sizeof(value),
                                 &value, &used, &count) || count != 1 || value.Type != EvtVarTypeUInt64) return 0;
      return value.UInt64Val;
    }

    Json check_access(SessionPolicy &policy, const SessionRequest &request, const std::string &mode,
                      std::optional<std::string_view> credential) {
      if (credential && (credential->empty() || credential->size() > 3072 ||
                         (mode != "pin" && mode != "password"))) return {{"ok",false}};
      auto result = policy.check(request, credential);
      if (result == SessionResult::allowed) return {{"ok",true}};
      if (result == SessionResult::retry_later) return {{"ok",false},{"limited",true}};
      if (result == SessionResult::denied && !credential) return {{"ok",false}};
      if (mode == "pin" && result == SessionResult::pending) policy.issue_pin(request);
      return {{"ok",true},{"ready",false},{"challenge",mode},{"rejected",result == SessionResult::denied}};
    }

    std::string verifier(const std::string &mode, const Json &password) {
      access_mode(mode);
      const auto &text = password.get_ref<const std::string &>();
      require((mode == "password") == !text.empty());
      return text.empty() ? "" : SessionPolicy::hash_password(text);
    }
  }

  Json Device::describe(const HivePolicy &policy) {
    const auto &rules = policy.management.json();
    return {{"mode",rules.at("mode")}, {"admins",rules.at("admins")}, {"join",policy.join},
            {"password",rules.at("lockedKey") != ""}};
  }

  HivePolicy Device::configuration(const Json &options, const std::string &self, const HivePolicy *old) {
    HivePolicy policy;
    auto mode = options.at("management").get<std::string>();
    std::set<std::string> admins;
    if (old) admins = options.at("admins").get<std::set<std::string>>();
    else if (mode == "restricted") admins.insert(self);

    const auto &password = options.at("managementPassword");
    if (old && password.is_null()) {
      auto kept = old->management.json();
      kept["mode"] = mode;
      kept["admins"] = admins;
      policy.management = Management::read(kept);
    } else policy.management = Management::create(mode, admins, password.get_ref<const std::string &>());

    policy.join = options.at("join").get<std::string>();
    if (old && options.at("joinPassword").is_null()) {
      if (policy.join == "password") {
        require(old->join == policy.join);
        policy.verifier = old->verifier;
      }
    }
    else policy.verifier = verifier(policy.join, options.at("joinPassword"));
    if (old) {
      policy.initial_session = old->initial_session;
      policy.session_verifier = old->session_verifier;
    }
    return policy;
  }

  Device::Device(const std::filesystem::path &directory) : profile(directory) {
    if (auto saved = profile.load()) {
      const auto &data = *saved;
      require(data.at("version") == 2);
      key = read_key(data.at("identity").get<std::string>());
      if (!data.at("hive").is_null()) hive = Household::restore(data.at("hive"));
      pending = data.at("pending");
      if (!pending.is_null()) Invitation::read(pending, release);
      local.rules = data.at("rules").get<decltype(local.rules)>();
      for (const auto &[peer, rule] : local.rules) {
        auto mode = access_mode(rule.first);
        if (peer.empty()) sessions.set_rule(mode, rule.second);
        else sessions.set_peer_rule(peer, mode, rule.second);
      }
      local.names = data.value("names", decltype(local.names){});
      local.phones = data.value("phones", decltype(local.phones){});
      local.reach = data.value("reach", decltype(local.reach){});
      local.paused = data.value("hostingPaused", data.value("privacy", true));
      local.previews = data.value("previews", "normal");
      local.resume_at = data.value("resumeAt", int64_t{});
      local.paused_boot = data.value("pausedBoot", uint64_t{});
      if (local.paused_boot && boot_record() > local.paused_boot) local.paused_boot = 0;
      const auto permissions = data.value("features", Json::object());
      for (const auto &[name, permission] : permissions.items()) {
        auto &choices = local.features[name];
        choices.peers = permission.at("peers").get<std::set<std::string>>();
        choices.refused = permission.value("refused", std::set<std::string>{});
        choices.stopped = permission.at("stopped").get<bool>();
        if (permission.contains("limits")) {
          const auto &limits = permission.at("limits");
          require(limits.is_object());
          for (const auto &[peer, mask] : limits.items()) {
            require(mask.is_number_unsigned() && mask >= 1 && mask <= 2);
            choices.limits[peer] = mask.get<unsigned>();
          }
        }
      }
      local.owner = data.value("owner", std::string{});
      if (data.contains("update")) {
        local.version = Version::read(data.at("update").at("runs"));
        local.settled = data.at("update").at("settled").get<std::set<std::string>>();
      }
      try {
        auto options = data.value("hostOptions", Json::object());
        options["hdr"] = data.value("offerHdr", "auto");
        local.options = read_host_options(options);
      }
      catch (const std::exception &) { /* A newer version offered other choices. Fall back to its defaults. */ }
    } else {
      key = generate_key();
      save(hive, pending, local);
    }
    if (profile.privacy_marker()) local.paused = privacy_pending = true;
    self = device_id(key.get());
    load_policy();
  }

  void Device::load_policy() {
    if (!hive) return;
    const auto &state = hive->state();
    enrollment.set_rule(access_mode(state.policy.join), state.policy.verifier);
    if (state.conflict() || !state.members.contains(self)) suspend();
  }

  void Device::network_changed() {
    std::lock_guard lock(mutex);
    suspend();
  }

  void Device::suspend() {
    ++epoch;
    synchronized.clear();
    forget_applicants();
    sessions.reset();
  }

  void Device::forget_applicants() {
    enrollment.reset();
    welcomed.reset();
    unlocked.clear();
  }

  void Device::save(const std::optional<Household> &next, const Json &invitation, const Local &access) const {
    if (recovery) {
      require(next && next->state().members.contains(self) && !next->state().members.contains(recovery->previous) &&
              std::ranges::includes(next->state().removed, recovery->removed));
    }
    // Older versions send full previews whenever hosting is on. Pause them on rollback.
    const bool legacy_pause = access.paused || access.previews != "normal";
    Json value = {{"version",2},{"names",access.names},{"phones",access.phones},{"reach",access.reach},{"rules",access.rules}, {"identity",private_pem(key.get())},
      {"hive",next ? next->snapshot() : Json(nullptr)}, {"pending",invitation},
      // "Go back" returns to a version that can't start without these two.
      {"paused", legacy_pause || access.minutes_left() != 0}, {"grants",Json::object()}, {"privacy",legacy_pause}, {"hostingPaused",access.paused},
      {"resumeAt",access.resume_at}, {"pausedBoot",access.paused_boot}, {"previews",access.previews},
      {"features",describe(access)}, {"owner",access.owner}, {"hostOptions",access.options}};
    // Older versions reject the whole host configuration if they see an unknown setting.
    if (access.options.contains("hdr")) {
      value["offerHdr"] = access.options.at("hdr");
      value["hostOptions"].erase("hdr");
    }
    if (!access.version.list.empty()) value["update"] = {{"runs",access.version.json()}, {"settled",access.settled}};
    profile.save(value);
  }

  void Device::commit(Household next, Local access) {
    std::optional<Household> candidate(std::move(next));
    // Setup asks who may stream from this PC. Without an answer nobody does without being asked about, whatever the Hive suggests.
    const bool fresh = !hive && !recovery && !access.rules.contains("");
    if (fresh) access.rules[""] = {"ask", ""};
    std::erase_if(access.names, [&](const auto &name) { return !candidate->state().members.contains(name.first); });
    std::erase_if(access.reach, [&](const auto &reach) { return !candidate->state().members.contains(reach.first); });
    std::erase_if(access.phones, [&](const auto &id) { return !candidate->state().members.contains(id); });
    for (auto &[name, permission] : access.features) {
      std::erase_if(permission.limits, [&](const auto &item) { return !item.first.empty() && !candidate->state().members.contains(item.first); });
      for (auto peers : {&permission.peers, &permission.refused})
        std::erase_if(*peers, [&](const auto &id) { return !candidate->state().members.contains(id); });
    }
    save(candidate, nullptr, access);
    recovery.reset();
    local = std::move(access);
    if (fresh) sessions.set_rule(SessionRule::ask);
    if (hive) {
      if (candidate->state().token_hash != hive->state().token_hash ||
          candidate->state().policy.json() != hive->state().policy.json()) forget_applicants();
      for (const auto &[id, pem] : candidate->state().members)
        if (!hive->state().members.contains(id)) enrollment.revoke(id);
      for (const auto &[id, pem] : hive->state().members)
        if (!candidate->state().members.contains(id)) sessions.revoke(id);
    }
    replacement.reset();
    hive = std::move(candidate);
    pending = nullptr;
    load_policy();
  }

  bool Device::live() const {
    return !unsaved && pending.is_null() && hive && hive->state().members.contains(self);
  }

  bool Device::includes(const std::string &peer) const {
    return live() && peer != self && hive->state().members.contains(peer);
  }

  bool Device::active() const {
    std::lock_guard lock(mutex);
    return live();
  }

  bool Device::member(const std::string &peer) const {
    std::lock_guard lock(mutex);
    return includes(peer);
  }

  bool Device::reachable(const std::string &peer) const {
    std::lock_guard lock(mutex);
    return includes(peer) && !hive->state().conflict();
  }

  uint64_t Device::stream_epoch(const std::string &peer) const {
    std::lock_guard lock(mutex);
    return recent_epoch(peer);
  }

  uint64_t Device::preview_epoch(const std::string &peer) const {
    std::lock_guard lock(mutex);
    if ((local.previews != "normal" && local.previews != "blur") || !permitted(peer) || effective_rule(peer) != "instant") return 0;
    return recent_epoch(peer);
  }

  uint64_t Device::recent_epoch(const std::string &peer) const {
    auto seen = synchronized.find(peer);
    if (seen == synchronized.end() || !includes(peer) || hive->state().conflict() ||
        std::chrono::steady_clock::now() - seen->second >= sync_lifetime) return 0;
    return epoch;
  }

  bool Device::storage_blocked() const {
    std::lock_guard lock(mutex);
    return unsaved.has_value();
  }

  void Device::retry_sync() {
    std::lock_guard lock(mutex);
    if (!unsaved) return;
    commit(*unsaved);
    unsaved.reset();
  }

  void Device::accept_sync(const std::string &peer, Household next) {
    if (next.heads() != hive->heads()) {
      // The signed history may revoke an active stream. Never fall back to its old grants.
      unsaved = std::move(next);
      try { commit(*unsaved); }
      catch (...) {
        suspend();
        throw;
      }
      unsaved.reset();
    }
    if (includes(peer) && !hive->state().conflict()) synchronized[peer] = std::chrono::steady_clock::now();
  }

  std::map<std::string,std::string> Device::members() const {
    std::lock_guard lock(mutex);
    std::map<std::string, std::string> list;
    if (live()) {
      for (const auto &[id, pem] : hive->state().members) {
        if (id == self) continue;
        const auto known = local.names.find(id), told = heard.find(id);
        list[id] = known != local.names.end() ? known->second : told != heard.end() ? told->second : id.substr(0,8);
      }
      // Each PC says its name itself. One that takes the name of another must not pass for it.
      std::map<std::string, std::vector<std::string>> same;
      for (const auto &[id, name] : list) {
        std::string plain;
        for (const unsigned char c : name) if (!std::isspace(c)) plain += char(std::tolower(c));
        same[plain].push_back(id);
      }
      for (const auto &[plain, ids] : same) if (ids.size() > 1) for (const auto &id : ids) list[id] += " · " + id.substr(0, 8);
    }
    return list;
  }

  std::map<std::string, std::string> Device::phones() const {
    std::lock_guard lock(mutex);
    std::map<std::string, std::string> list;
    for (const auto &id : local.phones) list[id] = local.names.at(id);
    return list;
  }

  void Device::hear_of(std::map<std::string, std::string> phones) {
    std::lock_guard lock(mutex);
    for (auto &[id, name] : phones)
      if (includes(id) && presentable(name)) heard.insert_or_assign(id, std::move(name));
  }

  bool Device::is_phone(const std::string &peer) const {
    std::lock_guard lock(mutex);
    return local.phones.contains(peer) || (heard.contains(peer) && !local.names.contains(peer));
  }

  void Device::remember(const std::string &peer, const std::string &name, const Reach &reach) {
    std::lock_guard lock(mutex);
    this->name(peer, name, false, reach);
  }

  std::map<std::string, Device::Reach> Device::reach() const {
    std::lock_guard lock(mutex);
    return live() ? local.reach : decltype(local.reach){};
  }

  void Device::name(const std::string &peer, const std::string &name, bool phone, const Reach &reach) {
    require(includes(peer) && presentable(name) && reach.outside.size() <= 15 && reach.cards.size() <= 8 &&
            std::ranges::all_of(reach.cards, [](const auto &card) {
              return card.size() == 12 && card.find_first_not_of("0123456789ABCDEF") == card.npos;
            }));
    const auto it = local.names.find(peer);
    const bool renaming = phone && it != local.names.end();
    if (it != local.names.end()) {
      const auto before = local.reach.find(peer);
      if (it->second == name && local.phones.contains(peer) == phone && reach == (before == local.reach.end() ? Reach{} : before->second)) return;
      // It says this itself, as often as it likes. That must not keep the disk busy.
      if (renaming && renamed.contains(peer) && std::chrono::steady_clock::now() - renamed.at(peer) < std::chrono::minutes(1)) return;
    }
    auto updated = local;
    updated.names[peer] = name;
    if (phone) updated.phones.insert(peer);
    else updated.phones.erase(peer);
    if (reach == Reach{}) updated.reach.erase(peer);
    else updated.reach[peer] = reach;
    save(hive, pending, updated);
    local = std::move(updated);
    if (renaming) renamed[peer] = std::chrono::steady_clock::now();
  }

  std::string Device::revision() const {
    return digest(Json(hive->heads()).dump());
  }

  void Device::runs(const Version &version) {
    std::lock_guard lock(mutex);
    if (local.version == version) return;
    local.version = version;
    if (hive) local.settled.insert(hive->state().wishes.begin(), hive->state().wishes.end());
    save(hive, pending, local);  // It applies anyway if the disk is full.
  }

  void Device::keep_only(const std::set<std::string> &features) {
    std::lock_guard lock(mutex);
    Local updated = local;
    bool less = false;
    for (auto &[name, permission] : updated.features) {
      if (features.contains(name) || permission.peers.empty()) continue;
      permission.peers.clear();
      less = true;
    }
    // The rules that let someone in belong to hosting. A block stays.
    if (!features.contains("Host")) {
      less |= std::erase_if(updated.rules, [](const auto &rule) { return !rule.first.empty() && rule.second.first != "block"; }) != 0;
      // Without one, an old profile lets everyone in.
      if (auto &rule = updated.rules[""]; rule.first != "ask" && rule.first != "block") {
        rule = {"ask", ""};
        less = true;
      }
    }
    if (!less) return;
    for (const auto &[peer, rule] : local.rules) if (!peer.empty() && !updated.rules.contains(peer)) sessions.clear_peer_rule(peer);
    if (const auto rule = updated.rules.find(""); rule != updated.rules.end()) sessions.set_rule(access_mode(rule->second.first), rule->second.second);
    change_features(std::move(updated), true);
  }

  void Device::forget(const std::string &feature) {
    std::lock_guard lock(mutex);
    Local updated = local;
    updated.features.erase(feature);
    if (feature == "Host") {
      for (const auto &[peer, rule] : local.rules) if (!peer.empty()) sessions.clear_peer_rule(peer);
      updated.rules = {{"", {"ask", ""}}};
      updated.options = Json::object();
      updated.previews = "normal";
      sessions.set_rule(SessionRule::ask);
    }
    change_features(std::move(updated), true);
  }

  // A wish names a version, and nobody else chooses the features of this PC. One from before Host and Viewer could be left out always brings both, so
  // it can only follow if it would find exactly what is here.
  std::optional<Version> Device::target() const {
    auto version = hive->state().update;
    if (version.features & roles) version.features = local.version.features;
    else if ((version.features | roles) != local.version.features) return {};
    return version;
  }

  bool Device::wanted() const {
    if (!hive || local.version.list.empty()) return false;
    const auto &state = hive->state();
    return !state.conflict() && !state.update_id.empty() && !local.settled.contains(state.update_id) && state.update.list != local.version.list;
  }

  std::optional<Version> Device::due() const {
    std::lock_guard lock(mutex);
    return live() && wanted() ? target() : std::nullopt;
  }

  void Device::settle(const Version &version) {
    std::lock_guard lock(mutex);
    require(live() && wanted() && target() == version);
    auto next = local;
    // The new version finds itself here. So a wish that arrives until then is still open.
    next.version = version;
    next.settled.insert(hive->state().wishes.begin(), hive->state().wishes.end());
    save(hive, pending, next);
    local = std::move(next);
  }

  Json Device::hive_info() const {
    std::lock_guard lock(mutex);
    if (!live()) return Json::object();
    auto &state = hive->state();
    Json result = describe(state.policy);
    result["conflict"] = state.conflict();
    if (state.disputed_author) result["disputedAuthor"] = true;
    if (state.conflict()) result["root"] = hive->root();
    result["self"] = self;
    result["revision"] = revision();
    result["canManage"] = !state.conflict() && state.policy.management.allows(self);
    if (!state.update_id.empty()) {
      const auto here = target();
      result["update"] = here.value_or(state.update).json();
      result["update"]["id"] = state.update_id;
      result["update"]["due"] = wanted() && here;
      if (wanted() && !here) result["update"]["unfit"] = true;
    }
    result["choices"] = Json::array();
    for (const auto &[id, choice] : state.choices) {
      auto entry = describe(choice);
      entry["id"] = id;
      result["choices"].push_back(std::move(entry));
    }
    return result;
  }

  // Whose rules a change has to follow. An endorsement follows those of its own side of a conflict.
  const Management &Device::authority(const Json &command) const {
    const auto &state = hive->state();
    return (command.at("op") == "endorse" ? state.choices.at(command.at("branch").get<std::string>()) : state.policy).management;
  }

  Json Device::manage(const Json &command) {
    std::lock_guard lock(mutex);
    require(live());
    if (command.at("revision") != revision()) throw Refused("changed");
    const auto &op = command.at("op");
    if (op == "startFresh") {
      require(hive->state().conflict() && command.at("root") == hive->root());
      // A local exit never changes the old Hive or grants access to the new one.
      auto next = Household::create(key.get(), hive->state().features);
      HivePolicy policy;
      policy.join = "block";
      next = next.configure(key.get(), policy);
      Local clean;
      clean.paused = true;
      clean.rules[""] = {"ask", ""};
      clean.version = local.version;
      save(next, nullptr, clean);
      suspend();
      for (const auto &[peer, rule] : local.rules) if (!peer.empty()) sessions.clear_peer_rule(peer);
      sessions.set_rule(SessionRule::ask);
      local = std::move(clean);
      hive = std::move(next);
      replacement.reset();
      load_policy();
      return {{"ok",true}};
    }
    if (op == "published") {
      require(replacement && command.at("ticket") == replacement->state().token_hash);
      commit(*replacement);
      return {{"ok",true}};
    }
    const auto &password = command.at("password").get_ref<const std::string &>();
    // Say what was wrong. Every signature below checks it again.
    if (!authority(command).allows(self)) throw Refused("rights");
    try { authority(command).prove(self, "password", password); }
    catch (const std::exception &) { throw Refused("password"); }
    if (op == "configure") {
      auto next = configuration(command, self, &hive->state().policy);
      commit(hive->configure(key.get(), next, password));
    } else if (op == "endorse") {
      commit(hive->endorse(key.get(), command.at("branch"), command.at("target"), password));
    } else if (op == "update") {
      commit(hive->update(key.get(), Version::read(command.at("version")), password));
    } else if (op == "remove") {
      auto target = command.at("id").get<std::string>();
      require(includes(target));
      commit(hive->rotate(key.get(), target, password));
    } else {
      require(op == "copy" || op == "replace");
      // The current invitation remains valid until the launcher publishes the new file.
      replacement.reset();
      if (op == "replace") replacement = hive->rotate(key.get(), {}, password);
      const auto &candidate = replacement ? *replacement : *hive;
      // It proves the membership and says nothing about features. Each PC chooses its own.
      return {{"ok",true},{"invitation",candidate.invite(key.get(), release, password, 0).dump()},{"root",candidate.root()},
              {"revision",revision()},{"ticket",replacement ? candidate.state().token_hash : ""}};
    }
    return {{"ok",true}};
  }

  bool Device::permitted(const std::string &peer) const {
    return includes(peer) && !hive->state().conflict() && !local.paused &&
           local.minutes_left() == 0 && effective_rule(peer) != "block";
  }

  bool Device::allowed(const std::string &peer) const {
    std::lock_guard lock(mutex);
    return permitted(peer);
  }

  bool Device::may_use(const std::string &peer, const std::string &feature, bool usually) const {
    std::lock_guard lock(mutex);
    if (!includes(peer) || hive->state().conflict()) return false;
    const auto found = local.features.find(feature);
    if (found == local.features.end()) return usually;
    return !found->second.stopped && (usually ? !found->second.refused.contains(peer) : found->second.peers.contains(peer));
  }

  bool Device::stopped(const std::string &feature) const {
    std::lock_guard lock(mutex);
    const auto found = local.features.find(feature);
    return found != local.features.end() && found->second.stopped;
  }

  void Device::allow(const std::string &peer, const std::string &feature, bool enabled) {
    std::lock_guard lock(mutex);
    require(includes(peer));
    Local updated = local;
    auto &choices = updated.features[feature];
    (enabled ? choices.peers : choices.refused).insert(peer);
    (enabled ? choices.refused : choices.peers).erase(peer);
    change_features(std::move(updated), !enabled);
  }

  void Device::change_features(Local updated, bool less) {
    // What is taken away is gone at once, even if it can't be saved.
    if (less) {
      local = updated;
      features_pending = true;
    }
    save(hive, pending, updated);
    features_pending = false;
    local = std::move(updated);
  }

  void Device::belongs_to(const std::string &user) {
    std::lock_guard lock(mutex);
    if (local.owner == user) return;
    Local updated = local;
    updated.features.clear();
    updated.owner = user;
    change_features(std::move(updated), true);
  }

  void Device::stop(const std::string &feature, bool enabled) {
    std::lock_guard lock(mutex);
    Local updated = local;
    updated.features[feature].stopped = enabled;
    change_features(std::move(updated), enabled);
  }

  unsigned Device::receive_mask(const std::string &feature, const std::string &peer) const {
    std::lock_guard lock(mutex);
    if (!includes(peer) || hive->state().conflict()) return 0;
    const auto found = local.features.find(feature);
    if (found == local.features.end()) return 3;
    const auto &choices = found->second;
    if (choices.stopped || choices.refused.contains(peer)) return 0;
    const auto limit = [&](const std::string &key) {
      const auto it = choices.limits.find(key);
      return it == choices.limits.end() ? 3u : it->second;
    };
    return limit("") & limit(peer);
  }

  void Device::set_receive(const std::string &feature, const std::string &peer, unsigned mask) {
    std::lock_guard lock(mutex);
    require(mask <= 3 && (peer.empty() || includes(peer)));
    Local updated = local;
    auto &choices = updated.features[feature];
    if (peer.empty()) choices.stopped = !mask;
    else {
      choices.peers.erase(peer);
      if (mask) choices.refused.erase(peer);
      else choices.refused.insert(peer);
    }
    if (mask == 1 || mask == 2) choices.limits[peer] = mask;
    else choices.limits.erase(peer);
    // A switch between two partial permissions can both revoke and grant access.
    // If saving fails, close this inbox rather than granting the new permission.
    try { change_features(std::move(updated), false); }
    catch (...) {
      auto &current = local.features[feature];
      if (peer.empty()) current.stopped = true;
      else current.refused.insert(peer);
      features_pending = true;
      throw;
    }
  }

  Json Device::describe(const Local &access) {
    auto result = Json::object();
    for (const auto &[name, permission] : access.features) {
      result[name] = {{"peers",permission.peers},{"refused",permission.refused},{"stopped",permission.stopped}};
      if (!permission.limits.empty()) result[name]["limits"] = permission.limits;
    }
    return result;
  }

  Json Device::permissions() const {
    std::lock_guard lock(mutex);
    return describe(local);
  }

  std::string Device::effective_rule(const std::string &peer) const {
    auto it = local.rules.find(peer);
    if (it == local.rules.end()) it = local.rules.find("");
    return it == local.rules.end() ? "instant" : it->second.first;
  }

  std::string Device::rule(const std::string &peer) const {
    std::lock_guard lock(mutex);
    if (!peer.empty() && !local.rules.contains(peer)) return "default";
    return effective_rule(peer);
  }

  void Device::set_rule(const std::string &peer, const std::string &mode, std::string_view password) {
    require((mode == "password") == !password.empty());
    auto hash = password.empty() ? std::string{} : SessionPolicy::hash_password(password);
    std::lock_guard lock(mutex);
    require(peer.empty() || includes(peer));
    Local updated = local;
    if (mode == "default") {
      require(!peer.empty());
      updated.rules.erase(peer);
    } else {
      access_mode(mode);
      updated.rules[peer] = {mode, hash};
    }
    save(hive, pending, updated);
    local = std::move(updated);
    if (mode == "default") sessions.clear_peer_rule(peer);
    else if (peer.empty()) sessions.set_rule(access_mode(mode), hash);
    else sessions.set_peer_rule(peer, access_mode(mode), hash);
  }

  Json Device::authorize(const SessionRequest &request, std::optional<std::string_view> credential) {
    std::lock_guard lock(mutex);
    if (!permitted(request.peer)) return {{"ok",false}};
    return check_access(sessions, request, effective_rule(request.peer), credential);
  }

  bool Device::answer(const SessionRequest &request, bool allow, std::string_view password) {
    std::lock_guard lock(mutex);
    if (request.operation == "join") {
      if (!live() || hive->state().conflict()) return false;
      if (!allow) return enrollment.cancel(request);
      try { hive->state().policy.management.prove(self, request.certificate, password); }
      catch (const std::exception &) { throw Refused("password"); }
      if (hive->state().policy.join != "pin") return enrollment.approve(request);
      for (const auto &prompt : enrollment.prompts()) if (prompt.peer == request.peer && prompt.certificate == request.certificate) unlocked = prompt.pin;
      return !unlocked.empty();
    }
    return permitted(request.peer) && (allow ? sessions.approve(request) : sessions.cancel(request));
  }

  void Device::let_in(const std::string &peer) {
    std::lock_guard lock(mutex);
    require(live() && !hive->state().conflict() && hive->state().policy.management.allows(self) && valid_id(peer));
    welcomed = {peer, std::chrono::steady_clock::now() + std::chrono::minutes(10)};
  }

  std::vector<SessionPolicy::Prompt> Device::prompts() {
    std::lock_guard lock(mutex);
    auto result = sessions.prompts();
    std::erase_if(result, [&](const auto &item) { return !permitted(item.peer); });
    return result;
  }

  Json Device::join_prompts() {
    std::lock_guard lock(mutex);
    auto incoming = Json::array();
    // Whoever shows the PIN lets someone in. So the password of the Hive comes first, if there is one.
    const bool locked = hive && hive->state().policy.management.json().at("lockedKey") != "";
    for (const auto &prompt : enrollment.prompts()) {
      const auto pin = locked && prompt.pin != unlocked ? "" : prompt.pin;
      incoming.push_back({{"id",prompt.peer},{"name",prompt.name},{"certificate",prompt.certificate},{"rule",pin.empty() ? "ask" : "pin"},{"pin",pin},{"joining",true}});
    }
    return incoming;
  }

  void Device::dismiss_prompts() {
    sessions.reset();
  }

  bool Device::paused() const {
    std::lock_guard lock(mutex);
    return local.paused;
  }

  int Device::Local::minutes_left() const {
    if (paused_boot) return -1;
    if (!resume_at) return 0;
    return static_cast<int>(std::clamp<int64_t>((resume_at - now_seconds() + 59) / 60, 0, 240));
  }

  int Device::hosting_minutes() const {
    std::lock_guard lock(mutex);
    return local.minutes_left();
  }

  bool Device::hosting() const {
    std::lock_guard lock(mutex);
    return live() && !local.paused && !local.minutes_left();
  }

  const Json &Device::Local::host_options() const {
    // Nonempty settings have already been validated on load or change.
    static const auto defaults = read_host_options(Json::object());
    return options.empty() ? defaults : options;
  }

  Json Device::host_options() const {
    std::lock_guard lock(mutex);
    return local.host_options();
  }

  std::string Device::preview_mode() const {
    std::lock_guard lock(mutex);
    return local.previews;
  }

  void Device::set_preview_mode(const std::string &mode) {
    require(mode == "normal" || mode == "blur" || mode == "hide");
    std::lock_guard lock(mutex);
    if (mode == local.previews) return;
    Local updated = local;
    updated.previews = mode;
    save(hive, pending, updated);
    local = std::move(updated);
  }

  bool Device::set_host_options(const Json &options) {
    auto next = read_host_options(options);
    std::lock_guard lock(mutex);
    if (next == local.host_options()) return false;
    Local updated = local;
    updated.options = std::move(next);
    save(hive, pending, updated);
    local = std::move(updated);
    return true;
  }

  bool Device::pause_hosting(int hours) {
    require(hours >= -1 && hours <= 4);
    const auto boot = hours == -1 ? boot_record() : 0;
    if (hours == -1 && !boot) {
      pause(true);
      return false;
    }
    std::lock_guard lock(mutex);
    Local updated = local;
    updated.paused_boot = boot;
    updated.resume_at = hours > 0 ? now_seconds() + hours * 3600 : 0;
    save_pause(std::move(updated), hours != 0);
    return true;
  }

  void Device::pause(bool value) {
    std::lock_guard lock(mutex);
    Local updated = local;
    updated.paused = value;
    save_pause(std::move(updated), value);
  }

  void Device::save_pause(Local updated, bool stop) {
    if (stop) sessions.reset();
    try {
      // A pending removal and the pause must reach disk together, even on offline shutdown.
      if (unsaved) {
        commit(*unsaved, std::move(updated));
        unsaved.reset();
      } else {
        save(hive, pending, updated);
        local = std::move(updated);
      }
      if (privacy_pending) profile.set_privacy_marker(false);
    } catch (...) {
      if (stop || privacy_pending) {
        local.paused = privacy_pending = true;
        profile.set_privacy_marker(true);
      }
      throw;
    }
    privacy_pending = false;
  }

  bool Device::privacy_saved() const {
    std::lock_guard lock(mutex);
    return !privacy_pending;
  }

  bool Device::retry_privacy() {
    std::lock_guard lock(mutex);
    try {
      if (features_pending) change_features(local, true);
      if (privacy_pending) save_pause(local, true);
    } catch (const std::exception &) { return false; }
    return true;
  }

  bool Device::can_rejoin(const Invitation &invite) const {
    return hive && pending.is_null() && !hive->state().conflict() && invite.root == hive->root() &&
           !invite.sponsors.contains(self) &&
           (!live() || digest(invite.token) != hive->state().token_hash);
  }

  std::string Device::purpose(const Invitation &invite) const {
    std::lock_guard lock(mutex);
    return can_rejoin(invite) ? "rejoin" : self == invite.issuer ? "founder" : live() && hive->root() == invite.root ? "member" : "join";
  }

  // No network runs meanwhile. The replacement lives in memory until a verified admission.
  void Device::rejoin(const Json &file) {
    auto invite = Invitation::read(file, release);
    std::lock_guard lock(mutex);
    require(can_rejoin(invite));
    recovery = Recovery{self, hive->state().removed};
    hive.reset();
    key = generate_key();
    self = device_id(key.get());
    pending = file;
  }

  bool Device::activate(const Json &file) {
    auto invite = Invitation::read(file, release);
    std::lock_guard lock(mutex);
    if (hive) {
      require(hive->root() == invite.root && hive->state().members.contains(self) &&
              hive->state().members.contains(invite.issuer) &&
              digest(invite.token) == hive->state().token_hash);
      if (!pending.is_null()) {
        require(pending == file);
        save(hive, nullptr, local);
        pending = nullptr;
      }
      return true;
    }
    if (pending != file) {
      if (!pending.is_null()) require(Invitation::read(pending, release).root == invite.root);
      save(hive, file, local);
      pending = file;
    }
    return false;
  }

  bool Device::invited_by(const std::string &peer) const {
    std::lock_guard lock(mutex);
    return !hive && !(recovery && recovery->approved) && !pending.is_null() && Invitation::read(pending, release).sponsors.contains(peer);
  }

  std::string Device::inviter() const {
    std::lock_guard lock(mutex);
    return hive || pending.is_null() ? std::string() : Invitation::read(pending, release).issuer;
  }

  Json Device::join_request(const std::string &sponsor) const {
    std::lock_guard lock(mutex);
    require(!hive && Invitation::read(pending, release).sponsors.contains(sponsor));
    return {{"op","join"}, {"invitation",pending}};
  }

  void Device::complete_join(const std::string &sponsor, const Json &reply) {
    std::lock_guard lock(mutex);
    require(!hive && reply.at("ok") == true);
    auto next = Household::join(Invitation::read(pending, release), sponsor, self, reply.at("copy"));
    if (recovery) recovery->approved = std::move(next);
    else commit(std::move(next));
  }

  bool Device::awaiting_confirmation() const {
    std::lock_guard lock(mutex);
    return recovery && recovery->approved;
  }

  void Device::confirm_rejoin() {
    std::lock_guard lock(mutex);
    require(recovery && recovery->approved);
    commit(*recovery->approved);
  }

  Json Device::synchronize(const std::string &peer, const std::set<std::string> &known) const {
    std::lock_guard lock(mutex);
    require(includes(peer));
    return {{"op","sync"}, {"heads",hive->heads()}, {"copy",hive->snapshot(known)}};
  }

  void Device::reconcile(const std::string &peer, const Json &reply) {
    std::lock_guard lock(mutex);
    require(includes(peer) && reply.at("ok") == true);
    auto heads = reply.at("heads").get<std::set<std::string>>();
    require(!heads.empty());
    accept_sync(peer, hive->merge(peer, reply.at("copy"), heads));
  }

  Json Device::handle(EVP_PKEY *authenticated, const Json &request) {
    const auto peer = device_id(authenticated);
    std::lock_guard lock(mutex);
    const Json denied = {{"ok",false}};
    if (!live() || peer == self) return denied;
    try {
      const auto &operation = request.at("op");
      if (operation == "join" || operation == "cancelJoin") {
        auto invite = Invitation::read(request.at("invitation"), release);
        hive->validate_invite(key.get(), authenticated, invite);
        const auto &policy = hive->state().policy;
        const auto &mode = policy.join;
        const bool known = operation == "join" && mode == "ask" && welcomed && welcomed->first == peer &&
                           std::chrono::steady_clock::now() < welcomed->second;
        if (!includes(peer) && !known && (mode != "instant" || operation == "cancelJoin")) {
          if (mode == "block") return denied;
          // Whoever answers here decides about the Hive. The new PC finds one where that is allowed.
          if ((mode == "ask" || mode == "pin") && !policy.management.allows(self)) return {{"ok",false},{"elsewhere",true}};
          if (request.size() == 2 && operation == "join") return {{"ok",true},{"begin",true}};
          const auto &nonce = request.at("nonce").get_ref<const std::string &>();
          const auto &name = request.at("name").get_ref<const std::string &>();
          require(valid_id(nonce) && presentable(name));
          SessionRequest attempt{peer, digest(self + invite.token + nonce + name), "join", name};
          if (operation == "cancelJoin") return {{"ok", enrollment.cancel(attempt)}};
          std::optional<std::string_view> credential;
          if (request.contains("credential")) credential = request.at("credential").get_ref<const std::string &>();
          require(request.size() == (credential ? 5u : 4u));
          auto access = check_access(enrollment, attempt, mode, credential);
          if (access.at("ok") == false || access.contains("challenge")) return access;
        } else require(operation == "join" && (request.size() == 2 ||
                       (request.size() == 4 && request.contains("name") && request.contains("nonce"))));
        auto next = hive->admit(key.get(), authenticated, invite);
        enrollment.revoke(peer);
        if (known) welcomed.reset();
        if (next.heads() != hive->heads()) commit(std::move(next));
        return {{"ok",true}, {"copy",hive->snapshot()}};
      }
      if (operation == "sync") {
        auto heads = request.at("heads").get<std::set<std::string>>();
        require(!heads.empty());
        accept_sync(peer, hive->merge(peer, request.at("copy"), heads));
        if (!includes(peer)) return denied;
        // Nobody can call a phone, and a new PC only once its network is private. So both bring their name along.
        if (request.contains("phone")) name(peer, request.at("phone").get<std::string>(), true);
        else if (request.contains("name") && !local.names.contains(peer)) name(peer, request.at("name").get<std::string>(), false);
        return {{"ok",true}, {"copy",hive->snapshot(heads)}, {"heads",hive->heads()}};
      }
    } catch (const std::exception &) {
      // Do not send storage, parser or membership details across the network.
    }
    return denied;
  }
}
