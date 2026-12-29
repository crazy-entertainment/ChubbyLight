#include "household.h"
#include "version.h"
#include "session_policy.h"
#include <algorithm>
#include <stdexcept>

namespace chubby {
  void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid household data");
  }

  Json parse_record(std::string_view bytes) {
    require(!bytes.empty() && bytes.size() <= 4 * 1024 * 1024);
    auto value = Json::parse(bytes, [](int depth, auto, auto &) {
      require(depth <= 16);
      return true;
    });
    // One serialization for signed records. Reject duplicate names and alternate encodings.
    require(value.is_object() && value.dump() == bytes);
    return value;
  }

  namespace {
    // A newer version may have features this one has never heard of.
    unsigned int selection(const Json &data) {
      const auto &mask = data.at("features");
      require(mask.is_number_unsigned() && mask.get<uint64_t>() <= most_features);
      return mask.get<unsigned int>();
    }

    Json seal(EVP_PKEY *author, const Json &body) {
      return {{"body", body}, {"signature", sign(author, body.dump())}};
    }

    void authenticate(const Json &envelope, EVP_PKEY *key, const char *purpose) {
      const auto &body = envelope.at("body");
      require(envelope.size() == 2 && body.at("format") == purpose &&
              verify(key, body.dump(), envelope.at("signature").get<std::string>()));
    }

    bool same_token(const std::string &a, const std::string &b) {
      return a.size() == 64 && b.size() == 64 && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
    }

    bool matches(const std::string &token, const std::string &hash) {
      return hash.empty() ? token.empty() : valid_id(token) && digest(token) == hash;
    }
  }

  Version Version::read(const Json &data) {
    require(data.is_object() && data.size() == 3 && data.at("built").is_number_unsigned());
    Version version{data.at("list").get<std::string>(), selection(data), data.at("built").get<uint64_t>()};
    require(valid_id(version.list));
    return version;
  }

  Json HivePolicy::json() const {
    return {{"management",management.json()}, {"join",join}, {"verifier",verifier},
            {"session",initial_session}, {"sessionVerifier",session_verifier}};
  }

  HivePolicy HivePolicy::read(const Json &data) {
    require(data.is_object() && data.size() == 5);
    HivePolicy policy{Management::read(data.at("management")), data.at("join"), data.at("verifier"),
                      data.at("session"), data.at("sessionVerifier")};
    SessionPolicy validator;
    validator.set_rule(access_mode(policy.join), policy.verifier);
    validator.set_rule(access_mode(policy.initial_session), policy.session_verifier);
    return policy;
  }

  bool Household::State::conflict() const {
    if (members.empty() || disputed_author || !choices.empty()) return true;
    const auto &admins = policy.management.json().at("admins");
    return !admins.empty() && std::ranges::none_of(admins, [&](const auto &id) {
      return members.contains(id.template get_ref<const std::string &>());
    });
  }

  Invitation Invitation::read(const Json &file, unsigned int expected_release) {
    const auto &body = file.at("body");
    auto author = read_public(body.at("sponsor").get<std::string>());
    authenticate(file, author.get(), "ChubbyLight/invitation/1");
    require(body.size() == 7 && body.at("release").is_number_unsigned() && body.at("release") == expected_release);
    Invitation result{body.at("root"), body.at("token"), device_id(author.get()), body.at("sponsors").get<std::set<std::string>>(), selection(body)};
    require(valid_id(result.root) && valid_id(result.token) && result.sponsors.contains(result.issuer) &&
            result.sponsors.size() <= 256 && std::ranges::all_of(result.sponsors, valid_id));
    return result;
  }

  Json Household::invite(EVP_PKEY *owner, unsigned int target_release, std::string_view password, std::optional<unsigned int> features) const {
    auto id = device_id(owner);
    require(!current.conflict() && !token.empty() && current.members.contains(id));
    current.policy.management.prove(id, token, password);
    auto ids = Json::array();
    for (const auto &[member, key] : current.members) ids.push_back(member);
    return seal(owner, {{"format","ChubbyLight/invitation/1"}, {"release", target_release}, {"root",root()},
      {"token",token}, {"sponsor",public_pem(owner)}, {"sponsors",ids}, {"features",features.value_or(current.features)}});
  }

  Household::History Household::ancestors(const std::set<std::string> &ids) const {
    History seen;
    for (const auto &id : ids) {
      auto i = index.at(id);
      seen |= changes[i].past;
      seen.set(i);
    }
    return seen;
  }

  Household::State Household::view(const History &included) const {
    State state;
    std::vector<size_t> ordered, controls;
    for (size_t i = 0; i < changes.size(); ++i) {
      if (!included.test(i)) continue;
      ordered.push_back(i);
      const auto &op = changes[i].signed_change.at("body").at("data").at("op");
      if (op == "rotate" || op == "remove") controls.push_back(i);
    }
    // Sort concurrent siblings deterministically, independent of which PC synchronized first.
    std::ranges::sort(ordered, [&](size_t a, size_t b) {
      auto left = changes[a].past.count(), right = changes[b].past.count();
      return left == right ? changes[a].id < changes[b].id : left < right;
    });
    std::map<std::string, History> sponsors;
    auto authorized = [&](const Record &entry) {
      const auto &issuer = entry.signed_change.at("body").at("by").get_ref<const std::string &>();
      return (sponsors[issuer] & entry.past).any();
    };
    auto crossed = [&](size_t i, const std::vector<size_t> &barriers) {
      return std::ranges::any_of(barriers, [&](size_t c) {
        return !changes[i].past.test(c) && !changes[c].past.test(i);
      });
    };
    // Each additional policy can only discard admissions, including those of other policy authors.
    // Narrow both bounds. Where two policies invalidate each other, admit neither side's new peers.
    auto barriers = [&](const std::vector<size_t> &prior) {
      sponsors.clear();
      auto next = controls;
      for (auto i : ordered) {
        const auto &entry = changes[i];
        const auto &op = entry.signed_change.at("body").at("data").at("op");
        if (op != "create" && !authorized(entry)) continue;
        if (op == "create" || (op == "admit" && !crossed(i, prior))) sponsors[entry.subject].set(i);
        if (op == "configure") next.push_back(i);
      }
      return next;
    };
    auto lower = controls;
    std::vector<size_t> upper;
    for (;;) {
      upper = barriers(lower);
      if (upper == lower) break;
      auto required = barriers(upper);
      if (required == lower || required == upper) break;
      lower = std::move(required);
    }
    std::vector<size_t> generations, policies, votes, rules, removals, wishes;
    for (auto i : ordered) {
      const auto &record = changes[i];
      const auto &body = record.signed_change.at("body");
      const auto &data = body.at("data");
      const auto &op = data.at("op");
      if (body.at("format") == "ChubbyLight/change/2") state.version2 = true;
      if (op == "remove") {
        state.removed.insert(record.subject);
        removals.push_back(i);
      }
      if (op == "update") state.wishes.insert(record.id);
      // Even a discarded replacement retires its predecessors. Only a surviving author can supply a new token.
      const bool generation = op == "create" || op == "rotate" || op == "remove";
      if (generation) std::erase_if(generations, [&](size_t old) { return record.past.test(old); });
      if (op != "create" && !authorized(record)) {
        // A concurrent invitation change can invalidate a policy author. Two
        // policies can also invalidate each other (in the upper bound only).
        // Neither case should silently restore earlier, possibly open rules.
        if (op == "configure" && (crossed(i, controls) || std::ranges::find(upper, i) != upper.end()))
          state.disputed_author = true;
        continue;
      }
      // Revocation and invitation replacement take precedence over simultaneous joins.
      if (op == "admit" && crossed(i, upper)) continue;
      if (op == "admit" || op == "create") state.members[record.subject] = data.at("key").get<std::string>();
      if (op == "create") state.features = selection(data);
      if (generation) generations.push_back(i);
      if (op == "configure") {
        std::erase_if(policies, [&](size_t prior) { return record.past.test(prior); });
        policies.push_back(i);
      }
      if (op == "endorse") votes.push_back(i);
      if (op == "configure") rules.push_back(i);
      if (op == "update") wishes.push_back(i);
    }
    // Whoever knew the other wishes comes after them. Of two that didn't know each other every PC picks the same.
    for (auto i : wishes) {
      const auto &body = changes[i].signed_change.at("body");
      // Everyone chooses what they claim to know. So a wish beside new rules, or beside the removal of whoever made it, doesn't count.
      auto beside = rules;
      for (auto removal : removals) if (body.at("by") == changes[removal].subject) beside.push_back(removal);
      if (crossed(i, beside)) continue;
      state.update_id = changes[i].id;
      state.update = Version::read(body.at("data").at("version"));
    }
    // A concurrent rotation cannot bring back the token known to a removed PC.
    for (int pass = 0; pass < 2; ++pass) {
      for (auto i : generations) {
        const auto &data = changes[i].signed_change.at("body").at("data");
        if ((data.at("op") == "remove") == (pass == 1)) state.token_hash = data.at("hash").get<std::string>();
      }
    }
    for (const auto &id : state.removed) state.members.erase(id);
    require(state.members.size() <= 256);
    if (state.disputed_author || policies.empty()) return state;
    auto data = [&](size_t i) -> const Json & { return changes[i].signed_change.at("body").at("data"); };
    for (auto i : policies) state.choices.emplace(changes[i].id, HivePolicy::read(data(i).at("policy")));
    if (policies.size() == 1) {
      state.policy = state.choices.begin()->second;
      state.choices.clear();
      return state;
    }
    // Only votes made after seeing every competing policy can resolve this conflict.
    std::map<std::string, std::vector<size_t>> latest;
    for (auto i : votes) {
      const auto &past = changes[i].past;
      if (!std::ranges::all_of(policies, [&](size_t p) { return past.test(p); })) continue;
      const auto &branch = data(i).at("branch").get_ref<const std::string &>();
      if (!state.choices.contains(branch)) continue;
      auto &ballots = latest[branch];
      std::erase_if(ballots, [&](size_t old) { return past.test(old); });
      ballots.push_back(i);
    }
    if (latest.size() == policies.size()) {
      std::set<std::string> targets;
      for (const auto &[branch, ballots] : latest)
        for (auto i : ballots) targets.insert(data(i).at("target").get<std::string>());
      if (targets.size() == 1 && state.choices.contains(*targets.begin())) {
        state.policy = state.choices.at(*targets.begin());
        state.choices.clear();
      }
    }
    return state;
  }

  size_t Household::append(const Json &envelope) {
    const auto &body = envelope.at("body");
    const auto &data = body.at("data");
    const auto &op = data.at("op");
    const auto author = body.at("by").get<std::string>();
    const auto id = digest(body.dump());
    if (auto found = index.find(id); found != index.end()) {
      require(changes[found->second].signed_change == envelope);
      return found->second;
    }
    const bool first = changes.empty();
    const auto parents = body.at("parents").get<std::set<std::string>>();
    bool v2 = body.at("format") == "ChubbyLight/change/2";
    require(body.size() == (v2 ? 5U : 4U) && data.is_object() && parents.size() == body.at("parents").size() &&
            first == parents.empty() && first == (op == "create") && changes.size() < History{}.size());
    auto past = ancestors(parents);
    const bool linear = parents == tips;
    const auto prior = linear ? current : view(past);
    auto key = read_public(first ? data.at("key").get<std::string>() : prior.members.at(author));
    require(device_id(key.get()) == author);
    require(v2 == (prior.version2 || op == "configure"));
    authenticate(envelope, key.get(), v2 ? "ChubbyLight/change/2" : "ChubbyLight/change/1");
    require(first || op == "endorse" || !prior.conflict());
    if (v2) {
      auto payload = body;
      payload.erase("proof");
      const auto &proof = body.at("proof").get_ref<const std::string &>();
      if (op == "admit") require(proof.empty());
      else {
        const auto &policy = op == "endorse" ? prior.choices.at(data.at("branch").get<std::string>()) : prior.policy;
        require(policy.management.verify(author, payload.dump(), proof));
      }
    }

    std::string subject;
    if (first || op == "admit") {
      require(first || (!prior.token_hash.empty() && prior.policy.join != "block"));
      subject = first ? author : device_id(read_public(data.at("key").get<std::string>()).get());
      require(data.size() == (first ? 4U : 2U) && !prior.members.contains(subject) && !prior.removed.contains(subject));
      if (first) selection(data);
    } else if (op == "remove") {
      subject = data.at("target").get<std::string>();
      require(data.size() == 3 && subject != author && prior.members.contains(subject));
    } else if (op == "configure") {
      require(data.size() == 2);
      auto policy = HivePolicy::read(data.at("policy"));
      for (const auto &admin : policy.management.json().at("admins"))
        require(prior.members.contains(admin.get_ref<const std::string &>()));
    } else if (op == "endorse") {
      require(v2 && data.size() == 3 && prior.choices.contains(data.at("target").get<std::string>()));
    } else if (op == "update") {
      require(data.size() == 2);
      Version::read(data.at("version"));
    } else require(op == "rotate" && data.size() == 2);
    if (first || op == "remove" || op == "rotate") {
      auto hash = data.at("hash").get<std::string>();
      require(valid_id(hash) && hash != prior.token_hash);
    }
    for (const auto &parent : parents) tips.erase(parent);
    tips.insert(id);
    index.emplace(id, changes.size());
    changes.push_back({envelope, id, subject, past});
    if (!linear || op == "configure" || op == "endorse") {
      current = view(ancestors(tips));
      return changes.size() - 1;
    }
    if (first || op == "admit") current.members[subject] = data.at("key").get<std::string>();
    if (first) current.features = selection(data);
    if (first || op == "rotate" || op == "remove") current.token_hash = data.at("hash").get<std::string>();
    if (op == "update") {
      current.wishes.insert(id);
      current.update_id = id;
      current.update = Version::read(data.at("version"));
    }
    if (op == "remove") {
      current.removed.insert(subject);
      current.members.erase(subject);
    }
    require(current.members.size() <= 256);
    return changes.size() - 1;
  }

  void Household::edit(EVP_PKEY *key, Json data, std::string_view password) {
    auto author = device_id(key);
    auto &op = data.at("op");
    bool v2 = current.version2 || op == "configure";
    Json body = {{"format",v2 ? "ChubbyLight/change/2" : "ChubbyLight/change/1"},
                 {"parents",tips}, {"by",author}, {"data",data}};
    if (v2) {
      const auto &policy = op == "endorse" ? current.choices.at(data.at("branch").get<std::string>()) : current.policy;
      auto proof = op == "admit" ? std::string{} : policy.management.prove(author, body.dump(), password);
      body["proof"] = std::move(proof);
    } else require(password.empty());
    append(seal(key, body));
  }

  Household Household::configure(EVP_PKEY *owner, const HivePolicy &policy, std::string_view password) const {
    auto next = *this;
    next.edit(owner, {{"op","configure"},{"policy",policy.json()}}, password);
    return next;
  }

  Household Household::endorse(EVP_PKEY *owner, const std::string &branch, const std::string &target,
                                std::string_view password) const {
    auto next = *this;
    next.edit(owner, {{"op","endorse"},{"branch",branch},{"target",target}}, password);
    return next;
  }

  Household Household::update(EVP_PKEY *owner, const Version &version, std::string_view password) const {
    require(!full());
    auto next = *this;
    next.edit(owner, {{"op","update"},{"version",version.json()}}, password);
    return next;
  }

  Household Household::create(EVP_PKEY *owner, unsigned int features) {
    require(features <= most_features);
    Household result;
    result.token = random_secret();
    result.edit(owner, {{"op","create"}, {"key",public_pem(owner)}, {"features",features}, {"hash",digest(result.token)}});
    return result;
  }

  void Household::validate_invite(EVP_PKEY *sponsor, EVP_PKEY *applicant, const Invitation &invite) const {
    auto id = device_id(sponsor);
    require(!current.conflict() && current.members.contains(id) && current.members.contains(invite.issuer) &&
            invite.sponsors.contains(id) && invite.root == root() && same_token(token, invite.token));
    require(!current.removed.contains(device_id(applicant)));
  }

  bool Household::full() const {
    size_t bytes = 0;
    for (const auto &change : changes) bytes += change.signed_change.dump().size();
    return changes.size() > 3400 || bytes > 2'900'000;
  }

  Household Household::admit(EVP_PKEY *sponsor, EVP_PKEY *applicant, const Invitation &invite) const {
    validate_invite(sponsor, applicant, invite);
    if (current.members.contains(device_id(applicant))) return *this;
    require(!full());
    auto next = *this;
    next.edit(sponsor, {{"op","admit"}, {"key",public_pem(applicant)}});
    return next;
  }

  Household Household::rotate(EVP_PKEY *owner, const std::string &remove, std::string_view password) const {
    auto next = *this;
    next.token = random_secret();
    Json data = {{"op",remove.empty() ? "rotate" : "remove"}, {"hash",digest(next.token)}};
    if (!remove.empty()) data["target"] = remove;
    next.edit(owner, data, password);
    return next;
  }

  Json Household::snapshot(const std::set<std::string> &known) const {
    return {{"token",token}, {"changes",delta(known)}};
  }

  Json Household::delta(const std::set<std::string> &known) const {
    History have;
    for (const auto &id : known) {
      if (index.contains(id)) have |= ancestors({id});
    }
    Json result = Json::array();
    for (size_t i = 0; i < changes.size(); ++i)
      if (!have.test(i)) result.push_back(changes[i].signed_change);
    return result;
  }

  Household::History Household::apply(const Json &update) {
    const auto &records = update.at("changes");
    require(records.is_array() && records.size() <= History{}.size() && update.size() == 2);
    History received;
    for (const auto &entry : records) {
      auto i = append(entry);
      received |= changes[i].past;
      received.set(i);
    }
    require(!changes.empty());
    return received;
  }

  Household Household::restore(const Json &copy) {
    Household result;
    result.apply(copy);
    result.token = copy.at("token").get<std::string>();
    require(matches(result.token, result.current.token_hash));
    return result;
  }

  Household Household::join(const Invitation &invite, const std::string &sponsor, const std::string &self, const Json &copy) {
    auto next = restore(copy);
    require(!next.current.conflict() && next.root() == invite.root && same_token(next.token, invite.token) && next.current.members.contains(invite.issuer) &&
            invite.sponsors.contains(sponsor) && next.current.members.contains(sponsor) &&
            next.current.members.contains(self));
    return next;
  }

  Household Household::merge(const std::string &sender, const Json &update, const std::set<std::string> &heads) const {
    require(!current.removed.contains(sender) && heads.size() <= History{}.size());
    auto next = *this;
    auto received = next.apply(update);
    // Any member can add changes without end. The rest of the space is for those that remove one.
    size_t bytes = 0;
    for (size_t i = 0; i < next.changes.size(); ++i) {
      bytes += next.changes[i].signed_change.dump().size();
      const auto &op = next.changes[i].signed_change.at("body").at("data").at("op");
      require(i < changes.size() || (i < 3500 && bytes < 3'000'000) || (op != "admit" && op != "update"));
    }
    auto branch = heads.empty() ? received : next.ancestors(heads);
    require((received & ~branch).none());
    // A sender valid on its own branch can lose membership during merge. Keep its signed removals.
    const auto incoming = branch.count() == next.changes.size() ? next.current : next.view(branch);
    auto secret = update.at("token").get<std::string>();
    require(incoming.members.contains(sender) && matches(secret, incoming.token_hash));
    if (next.current.token_hash.empty()) next.token.clear();
    else if (incoming.token_hash == next.current.token_hash) next.token = std::move(secret);
    else require(current.token_hash == next.current.token_hash);
    return next;
  }
}
