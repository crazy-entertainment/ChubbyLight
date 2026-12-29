#pragma once
#include "profile.h"
#include "version.h"
#include "session_policy.h"
#include <mutex>

namespace chubby {
  class Device {
  public:
    static constexpr auto sync_lifetime = std::chrono::seconds(16);
    explicit Device(const std::filesystem::path &directory);
    EVP_PKEY *identity() const { return key.get(); }
    const std::string &id() const { return self; }
    bool active() const;
    bool member(const std::string &peer) const;
    bool reachable(const std::string &peer) const;
    uint64_t stream_epoch(const std::string &peer) const;
    uint64_t preview_epoch(const std::string &peer) const;
    bool storage_blocked() const;
    void retry_sync();
    void network_changed();
    // Which version runs here. Another one than the last time settles what the Hive wanted before, whoever installed it.
    void runs(const Version &version);
    // Only what was chosen for this PC keeps its permissions. Whoever adds something again starts without those from before.
    void keep_only(const std::set<std::string> &features);
    // The user doesn't want to find anything of it again either.
    void forget(const std::string &feature);
    // The version that the Hive wants here and that this PC hasn't tried yet, with the features of this PC.
    std::optional<Version> due() const;
    // It is about to be installed. Whatever comes of it, nothing tries it again until someone asks for it again. Throws if the Hive
    // wants something else by now.
    void settle(const Version &version);
    Json hive_info() const;
    // Why the Hive didn't change: "changed" since the user looked, "rights" or "password".
    struct Refused : std::runtime_error { using runtime_error::runtime_error; };
    Json manage(const Json &command);
    std::map<std::string, std::string> members() const;
    // Phones see and control PCs, but offer nothing themselves. Each PC tells the others which ones came by.
    std::map<std::string, std::string> phones() const;
    void hear_of(std::map<std::string, std::string> phones);
    bool is_phone(const std::string &peer) const;
    // What stays known of a PC that is off. How to get to one that isn't found at home: its address in Tailscale or nothing, and its network cards, which can wake it.
    struct Reach {
      std::string outside;
      std::vector<std::string> cards;
      bool hosts = true;  // Whether it can share its screen at all. It may be off when someone here looks.
      bool operator==(const Reach &) const = default;
    };
    // What a PC says about itself.
    void remember(const std::string &peer, const std::string &name, const Reach &reach = {});
    std::map<std::string, Reach> reach() const;
    // Whether this PC may stream from us now.
    bool allowed(const std::string &peer) const;
    // An optional feature that lets another PC do more than watch needs a permission of its own, for each PC. It is off
    // until the user here gives it, and pausing or blocking streams doesn't change it. One that only belongs to a stream
    // is usually on, until the user here takes it away. A stopped feature lets nobody in.
    bool may_use(const std::string &peer, const std::string &feature, bool usually = false) const;
    bool stopped(const std::string &feature) const;
    void allow(const std::string &peer, const std::string &feature, bool enabled);
    void stop(const std::string &feature, bool enabled);
    // The empty peer sets the ceiling. A member can only narrow it.
    unsigned receive_mask(const std::string &feature, const std::string &peer) const;
    void set_receive(const std::string &feature, const std::string &peer, unsigned mask);
    Json permissions() const;
    void pause(bool value);
    bool paused() const;
    bool privacy_saved() const;
    // Saves what the disk refused when the user here switched something off. It applies anyway meanwhile.
    bool retry_privacy();
    // The Windows user who controls this PC. Whoever comes after them starts without their permissions.
    void belongs_to(const std::string &user);
    bool pause_hosting(int hours);
    int hosting_minutes() const;
    // Whether this PC shares at all, whoever asks.
    bool hosting() const;
    std::string preview_mode() const;
    void set_preview_mode(const std::string &mode);
    Json host_options() const;
    bool set_host_options(const Json &options);
    std::string rule(const std::string &peer) const;
    void set_rule(const std::string &peer, const std::string &mode, std::string_view password);
    Json authorize(const SessionRequest &request, std::optional<std::string_view> credential);
    // Letting a device join is managing the Hive, so it may need the password of the Hive.
    bool answer(const SessionRequest &request, bool allow, std::string_view password = {});
    // Someone here has just looked at this device and said yes. So the Hive's rule doesn't ask about it once more, for a few minutes and only here.
    void let_in(const std::string &peer);
    std::vector<SessionPolicy::Prompt> prompts();
    void dismiss_prompts();
    Json join_prompts();

    // The preparer pins its own key locally. Only the public invitation travels.
    Json prepare(const Json &options = nullptr);
    bool activate(const Json &file);
    // What an invitation would do on this PC: "rejoin", or it is already the "founder" or a "member". Otherwise "join".
    std::string purpose(const Invitation &invite) const;
    void rejoin(const Json &file);
    bool awaiting_confirmation() const;
    void confirm_rejoin();
    Json recover(std::string_view password) const;
    Json draft() const;
    bool invited_by(const std::string &peer) const;
    // The PC that made the invitation. It may already know this one.
    std::string inviter() const;
    Json join_request(const std::string &sponsor) const;
    void complete_join(const std::string &sponsor, const Json &reply);
    Json synchronize(const std::string &peer, const std::set<std::string> &known = {}) const;
    void reconcile(const std::string &peer, const Json &reply);
    Json handle(EVP_PKEY *authenticated, const Json &request);

  private:
    struct Local {
      bool paused = false;
      std::string previews = "normal";
      int64_t resume_at = 0;
      uint64_t paused_boot = 0;
      int minutes_left() const;
      struct Permission {
        std::set<std::string> peers, refused;
        bool stopped = false;
        std::map<std::string, unsigned> limits;
      };
      std::map<std::string, Permission> features;
      std::string owner;  // Who gave them.
      Version version;                // What ran here the last time,
      std::set<std::string> settled;  // and the wishes of the Hive that this PC has nothing left to do for.
      std::map<std::string,std::string> names;
      std::map<std::string, Reach> reach;
      std::set<std::string> phones;
      Json options = Json::object();
      const Json &host_options() const;
      // An empty peer ID is the local default. Only the verifier goes to disk.
      std::map<std::string, std::pair<std::string, std::string>> rules;
    };
    static Json describe(const HivePolicy &policy);
    static Json describe(const Local &access);
    static HivePolicy configuration(const Json &options, const std::string &self, const HivePolicy *old = nullptr);
    mutable std::mutex mutex;
    Profile profile;
    Key key{nullptr, EVP_PKEY_free};
    std::string self;
    std::map<std::string, std::string> heard;  // Phones that only another PC has met. What someone else says never goes to disk.
    std::map<std::string, std::chrono::steady_clock::time_point> renamed;
    std::optional<Household> hive, replacement, unsaved;
    std::optional<std::pair<std::string, std::chrono::steady_clock::time_point>> welcomed;
    std::string unlocked;  // The PIN for joining that someone with the password of the Hive has asked to see. The next one is hidden again.
    std::map<std::string, std::chrono::steady_clock::time_point> synchronized;
    uint64_t epoch = 1;
    void accept_sync(const std::string &peer, Household next);
    uint64_t recent_epoch(const std::string &peer) const;
    void suspend();
    std::string revision() const;
    Json pending;
    struct Recovery {
      std::string previous;
      std::set<std::string> removed;
      std::optional<Household> approved;
    };
    std::optional<Recovery> recovery;
    Local local;
    bool privacy_pending = false, features_pending = false;
    void save_pause(Local updated, bool stop);
    void change_features(Local updated, bool less);
    SessionPolicy sessions;
    SessionPolicy enrollment{std::chrono::steady_clock::now, SessionPolicy::Purpose::enrollment};
    void load_policy();
    bool can_rejoin(const Invitation &invite) const;
    bool wanted() const;
    std::optional<Version> target() const;
    const Management &authority(const Json &command) const;
    void forget_applicants();
    std::string effective_rule(const std::string &peer) const;

    bool live() const;
    bool includes(const std::string &peer) const;
    void name(const std::string &peer, const std::string &name, bool phone, const Reach &reach = {});
    bool permitted(const std::string &peer) const;
    void save(const std::optional<Household> &next, const Json &invitation, const Local &access) const;
    void commit(Household next) { commit(std::move(next), local); }
    void commit(Household next, Local access);
  };
  NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Device::Reach, outside, cards, hosts)
}
