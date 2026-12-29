#pragma once
#include "identity.h"
#include "management.h"
#include <nlohmann/json.hpp>
#include <bitset>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace chubby {
  using Json = nlohmann::json;

  Json parse_record(std::string_view bytes);
  void require(bool ok);

  struct HivePolicy {
    Management management;
    std::string join = "instant", verifier;
    // Older versions gave every new PC this rule for its own streams. Now each PC decides that itself, so it is only kept for them.
    std::string initial_session = "ask", session_verifier;
    Json json() const;
    static HivePolicy read(const Json &data);
  };

  struct Invitation {
    std::string root, token, issuer;
    std::set<std::string> sponsors;
    unsigned int features;
    static Invitation read(const Json &file, unsigned int release);
  };

  // A version of ChubbyLight: the hash of its signed list of files, which of its features, and when it was built, in seconds since 1970.
  struct Version {
    std::string list;
    unsigned int features = 0;
    uint64_t built = 0;
    // The list says when it was built. Whoever tells about a version could say anything.
    bool operator==(const Version &other) const { return list == other.list && features == other.features; }
    Json json() const { return {{"list",list}, {"features",features}, {"built",built}}; }
    static Version read(const Json &data);
  };

  // An edit returns a candidate. Publish it only after durable local storage succeeds.
  class Household {
  public:
    struct State {
      std::map<std::string, std::string> members;
      std::set<std::string> removed;
      HivePolicy policy;
      bool disputed_author = false;
      std::map<std::string,HivePolicy> choices;
      bool version2 = false;
      bool conflict() const;
      std::string token_hash;
      unsigned int features = 0;  // With which it began. A PC has those of its version.
      // The version that every PC should have, and which change said so. Empty until someone asks for one.
      std::string update_id;
      Version update;
      std::set<std::string> wishes;  // All that were ever made, also those that don't count.
    };

    static Household create(EVP_PKEY *owner, unsigned int features);
    static Household restore(const Json &copy);
    static Household join(const Invitation &invite, const std::string &sponsor,
                          const std::string &self, const Json &copy);
    // The features are those of the file that carries the invitation.
    Json invite(EVP_PKEY *owner, unsigned int release, std::string_view password = {}, std::optional<unsigned int> features = {}) const;
    Household configure(EVP_PKEY *owner, const HivePolicy &policy, std::string_view password = {}) const;
    Household endorse(EVP_PKEY *owner, const std::string &branch, const std::string &target,
                      std::string_view password = {}) const;
    Household update(EVP_PKEY *owner, const Version &version, std::string_view password = {}) const;
    void validate_invite(EVP_PKEY *sponsor, EVP_PKEY *applicant, const Invitation &invite) const;
    Household admit(EVP_PKEY *sponsor, EVP_PKEY *applicant, const Invitation &invite) const;
    Household rotate(EVP_PKEY *owner, const std::string &remove = {}, std::string_view password = {}) const;

    const State &state() const { return current; }
    const std::string &root() const { return changes.front().id; }
    const std::set<std::string> &heads() const { return tips; }
    Json snapshot(const std::set<std::string> &known = {}) const;
    Json delta(const std::set<std::string> &known) const;
    Household merge(const std::string &sender, const Json &delta, const std::set<std::string> &heads = {}) const;

  private:
    // shortcut: bound replay and ancestry work until signed checkpoints replace full history.
    using History = std::bitset<4096>;
    struct Record {
      Json signed_change;
      std::string id, subject;
      History past;
    };
    std::vector<Record> changes;
    std::map<std::string, size_t> index;
    std::set<std::string> tips;
    std::string token;
    State current;

    Household() = default;
    History ancestors(const std::set<std::string> &ids) const;
    // Whether only changes that manage the Hive still fit. Before the others refuse one, see merge().
    bool full() const;
    State view(const History &included) const;
    size_t append(const Json &envelope);
    void edit(EVP_PKEY *author, Json data, std::string_view password = {});
    History apply(const Json &update);
  };
}
