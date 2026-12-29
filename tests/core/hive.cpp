#include "check.h"
#include "household.h"
#include "version.h"
#include <cstdio>
#include <stdexcept>

using namespace chubby;


void membership() {
  auto a = generate_key(), b = generate_key(), c = generate_key(), d = generate_key();
  auto alice = device_id(a.get()), bob = device_id(b.get()), charlie = device_id(c.get());
  auto initial = Household::create(a.get(), 3);
  Json file = initial.invite(a.get(), 1);
  CHECK(file.dump().find("PRIVATE KEY") == std::string::npos);
  auto invite = Invitation::read(parse_record(file.dump()), 1);
  rejected([&] { Invitation::read(file, 2); });
  auto wrong = file;
  wrong["body"]["features"] = 0U;
  rejected([&] { Invitation::read(wrong, 1); });
  rejected([&] { parse_record(R"({"key":1,"key":2})"); });
  rejected([&] { Household::join(invite, alice, bob, initial.snapshot()); });
  auto both = initial.admit(a.get(), b.get(), invite);
  auto peer = Household::join(invite, alice, bob, parse_record(both.snapshot().dump()));
  CHECK(peer.state().members == both.state().members && peer.heads() == both.heads());
  CHECK(both.delta(peer.heads()).empty() && both.delta(initial.heads()).size() == 1);
  CHECK(both.admit(a.get(), b.get(), invite).heads() == both.heads());
  auto copy = both.snapshot();
  copy["changes"][1]["body"]["data"]["key"] = public_pem(c.get());
  rejected([&] { Household::restore(copy); });
  rejected([&] { both.rotate(c.get()); });
  rejected([&] { both.rotate(a.get(), alice); });
  auto next = both.rotate(b.get(), alice);
  rejected([&] { next.admit(b.get(), c.get(), invite); });
  rejected([&] { next.merge(alice, both.snapshot()); });
  auto fresh = Invitation::read(next.invite(b.get(), 1), 1);
  rejected([&] { next.admit(b.get(), a.get(), fresh); });
  auto later = next.admit(b.get(), c.get(), fresh);
  CHECK(later.state().members.contains(charlie) && later.state().removed.contains(alice));
  CHECK(Household::restore(later.snapshot()).heads() == later.heads());
  auto offline = initial.rotate(a.get());
  auto synced = both.merge(alice, offline.snapshot());
  CHECK(!synced.state().members.contains(bob));
  CHECK(offline.merge(alice, both.snapshot()).state().members == synced.state().members);
  auto concurrent = both.rotate(a.get());
  CHECK(concurrent.merge(bob, next.snapshot()).state().token_hash == next.state().token_hash);
  auto left = both.admit(a.get(), c.get(), invite);
  auto right = peer.admit(b.get(), d.get(), Invitation::read(peer.invite(b.get(), 1), 1));
  auto merged = left.merge(bob, right.snapshot());
  CHECK(merged.state().members.size() == 4 && merged.state().members == right.merge(alice, left.snapshot()).state().members);
  for (unsigned mask : {0u, 4u, 7u, 8u, 15u}) {
    auto chosen = Household::create(a.get(), mask);
    CHECK(Household::restore(chosen.snapshot()).state().features == mask);
    CHECK(Invitation::read(chosen.invite(a.get(), 1), 1).features == mask);
  }
  rejected([&] { Household::create(a.get(), most_features + 1); });
  std::puts("PASS invitation, retry, offline edits, removal, merge, tamper rejection");
}

void offline_recovery() {
  auto a = generate_key(), b = generate_key(), c = generate_key(), d = generate_key();
  auto alice = device_id(a.get()), bob = device_id(b.get()), charlie = device_id(c.get()), dan = device_id(d.get());
  auto first = Household::create(a.get(), 1);
  auto invite = Invitation::read(first.invite(a.get(), 1), 1);
  auto both = first.admit(a.get(), b.get(), invite);

  // C's admission loses to B's replacement. Its signed removal of D still counts.
  auto common = both.admit(a.get(), d.get(), invite);
  auto left = common.admit(a.get(), c.get(), invite).rotate(c.get(), dan);
  auto right = common.rotate(b.get());
  auto delta = left.snapshot(common.heads());
  auto direct = right.merge(charlie, delta, left.heads());
  auto relay = right.merge(alice, left.snapshot());
  auto reverse = left.merge(bob, right.snapshot());
  rejected([&] { right.merge(charlie, delta, common.heads()); });
  rejected([&] { right.merge(dan, delta, left.heads()); });
  rejected([&] { right.merge(charlie, left.snapshot(left.heads()), left.heads()); });
  auto wrong = delta;
  wrong["token"] = invite.token;
  rejected([&] { right.merge(charlie, wrong, left.heads()); });
  for (const auto *merged : {&direct, &relay, &reverse}) {
    CHECK(merged->state().members == both.state().members && merged->state().removed.contains(dan));
    CHECK(merged->state().token_hash == right.state().token_hash && merged->heads() == direct.heads());
    CHECK(Household::restore(merged->snapshot()).state().removed.contains(dan));
  }
  auto unchanged = direct.merge(bob, relay.snapshot(direct.heads()), relay.heads());
  CHECK(unchanged.heads() == direct.heads());

  // Both replacements were signed by newly admitted PCs. Neither can supply the next invitation.
  left = both.admit(a.get(), c.get(), invite).rotate(c.get());
  right = both.admit(a.get(), d.get(), invite).rotate(d.get());
  auto one = left.merge(bob, right.snapshot());
  auto two = right.merge(alice, left.snapshot());
  CHECK(one.heads() == two.heads());
  for (const auto *merged : {&one, &two}) {
    auto restart = Household::restore(merged->snapshot());
    CHECK(restart.state().members == both.state().members && restart.state().token_hash.empty());
    rejected([&] { restart.invite(a.get(), 1); });
    rejected([&] { restart.admit(a.get(), c.get(), invite); });
    auto stale = restart.snapshot();
    stale["token"] = invite.token;
    rejected([&] { Household::restore(stale); });
  }
  auto fresh = one.rotate(a.get());
  auto recovered = two.merge(alice, fresh.snapshot(two.heads()), fresh.heads());
  auto replacement = Invitation::read(recovered.invite(b.get(), 1), 1);
  CHECK(replacement.token != invite.token && recovered.state().token_hash == fresh.state().token_hash);
  CHECK(recovered.admit(b.get(), c.get(), replacement).state().members.contains(charlie));
  std::puts("PASS discarded admissions, retained removals and recovery without reviving old invitations");
}

void management() {
  auto a = generate_key(), b = generate_key(), c = generate_key(), d = generate_key();
  auto alice = device_id(a.get()), bob = device_id(b.get()), charlie = device_id(c.get()), dan = device_id(d.get());
  auto initial = Household::create(a.get(), 3);
  auto invite = Invitation::read(initial.invite(a.get(), 1), 1);
  auto common = initial.admit(a.get(), b.get(), invite).admit(a.get(), c.get(), invite);
  auto secret = random_secret();
  HivePolicy locked{Management::create("protected", {}, secret), "pin", ""};
  auto protected_hive = common.configure(b.get(), locked);
  CHECK(!protected_hive.state().conflict() && protected_hive.state().version2);
  CHECK(protected_hive.snapshot().dump().find(secret) == std::string::npos);
  rejected([&] { protected_hive.invite(a.get(), 1); });
  rejected([&] { protected_hive.rotate(b.get()); });
  rejected([&] { protected_hive.rotate(c.get(), bob, "wrong"); });
  rejected([&] { protected_hive.configure(a.get(), {}); });
  CHECK(!protected_hive.invite(c.get(), 1, secret).empty());
  auto managed = protected_hive.rotate(a.get(), {}, secret);
  CHECK(Household::restore(managed.snapshot()).state().token_hash == managed.state().token_hash);
  // A valid device signature cannot replace the management proof, even on a legacy record.
  for (bool legacy : {false,true}) {
    auto invalid = managed.snapshot();
    auto &entry = invalid["changes"].back();
    auto &body = entry["body"];
    if (legacy) {
      body["format"] = "ChubbyLight/change/1";
      body.erase("proof");
    } else {
      invalid["token"] = secret;
      body["data"]["hash"] = digest(secret);
    }
    entry["signature"] = sign(a.get(), body.dump());
    rejected([&] { Household::restore(invalid); });
  }

  HivePolicy only_a{Management::create("restricted", {alice}), "ask", ""};
  HivePolicy only_b{Management::create("restricted", {bob}, secret), "pin", ""};
  HivePolicy only_c{Management::create("restricted", {charlie}), "block", ""};
  auto restricted = protected_hive.configure(b.get(), only_a, secret);
  rejected([&] { restricted.invite(b.get(), 1); });
  rejected([&] { restricted.rotate(c.get()); });
  rejected([&] { restricted.rotate(b.get()); });
  rejected([&] { restricted.configure(a.get(), {Management::create("restricted", {dan}), "ask", ""}); });
  rejected([&] { restricted.configure(a.get(), {Management{}, "password", "invalid"}); });
  CHECK(restricted.rotate(a.get()).state().policy.join == "ask");
  auto left = common.configure(a.get(), only_a);
  auto right = common.configure(b.get(), only_b);
  auto extra = common.configure(c.get(), only_c);
  rejected([&] { extra.admit(a.get(), d.get(), invite); });
  CHECK(extra.admit(a.get(), b.get(), invite).heads() == extra.heads());
  auto bad = extra.snapshot();
  Json blocked = {{"format","ChubbyLight/change/2"},{"parents",extra.heads()},{"by",alice},{"proof",""},
                  {"data",{{"op","admit"},{"key",public_pem(d.get())}}}};
  bad["changes"].push_back({{"body",blocked},{"signature",sign(a.get(), blocked.dump())}});
  rejected([&] { Household::restore(bad); });
  auto x = *left.heads().begin(), y = *right.heads().begin();
  auto first = left.merge(bob, right.snapshot());
  auto other = right.merge(alice, left.snapshot());
  CHECK(first.state().conflict() && first.state().choices.size() == 2 && first.heads() == other.heads());
  rejected([&] { first.endorse(b.get(), x, y); });
  rejected([&] { first.configure(a.get(), {}); });
  rejected([&] { first.admit(a.get(), d.get(), invite); });
  rejected([&] { first.invite(a.get(), 1); });
  auto vote = Household::restore(first.endorse(a.get(), x, x).snapshot());
  CHECK(vote.state().conflict());
  auto split = vote.endorse(b.get(), y, y, secret);
  CHECK(split.state().conflict());
  auto won = split.endorse(b.get(), y, x, secret);
  auto mirrored = other.merge(alice, won.snapshot());
  CHECK(!won.state().conflict() && !mirrored.state().conflict() && mirrored.state().policy.join == "ask");
  CHECK(!won.state().policy.management.allows(bob));
  auto third = won.merge(charlie, extra.snapshot());
  CHECK(third.state().conflict() && third.state().choices.size() == 3);
  CHECK(extra.merge(alice, won.snapshot()).state().conflict());

  auto pair = initial.admit(a.get(), b.get(), invite);
  auto removed_a = pair.rotate(b.get(), alice).snapshot();
  auto removed_b = pair.rotate(a.get(), bob).snapshot();
  auto empty = removed_a;
  auto &records = empty["changes"];
  records.push_back(removed_b["changes"].back());
  if (digest(records[2]["body"].dump()) < digest(records[3]["body"].dump())) empty["token"] = removed_b["token"];
  for (int order = 0; order < 2; ++order) {
    auto alone = Household::restore(empty);
    CHECK(alone.state().members.empty() && alone.state().conflict());
    std::swap(records[2], records[3]);
  }
  auto old_generation = pair.admit(a.get(), c.get(), invite).configure(c.get(), only_c);
  auto fresh = pair.rotate(b.get());
  fresh = fresh.admit(b.get(), d.get(), Invitation::read(fresh.invite(b.get(), 1), 1));
  for (auto &state : {old_generation.merge(bob, fresh.snapshot()), fresh.merge(alice, old_generation.snapshot())}) {
    auto restored = Household::restore(state.snapshot());
    CHECK(restored.state().members.contains(dan) && !restored.state().members.contains(charlie));
    CHECK(restored.state().conflict() && restored.state().disputed_author);
    rejected([&] { restored.invite(b.get(), 1); });
    rejected([&] { restored.configure(b.get(), {}); });
  }
  auto stale = pair.admit(a.get(), c.get(), invite).configure(c.get(), only_c);
  auto readmitted = pair.rotate(b.get());
  readmitted = readmitted.admit(b.get(), c.get(), Invitation::read(readmitted.invite(b.get(), 1), 1));
  for (const auto &merged : {stale.merge(bob, readmitted.snapshot()), readmitted.merge(alice, stale.snapshot())}) {
    auto restored = Household::restore(merged.snapshot());
    CHECK(restored.state().members.contains(charlie));
    CHECK(restored.state().conflict() && restored.state().disputed_author);
  }
  auto revoked = pair.rotate(b.get(), alice);
  auto blocked_merge = old_generation.merge(bob, revoked.snapshot());
  CHECK(blocked_merge.state().conflict() && blocked_merge.state().removed.contains(alice));
  rejected([&] { blocked_merge.rotate(b.get()); });
  // Two new members change access before learning of each other's admission.
  auto rival = pair.admit(b.get(), d.get(), Invitation::read(pair.invite(b.get(), 1), 1))
                   .configure(d.get(), {Management::create("restricted", {dan}), "ask", ""});
  for (const auto &merged : {rival.merge(alice, old_generation.snapshot()), old_generation.merge(bob, rival.snapshot())}) {
    auto restored = Household::restore(merged.snapshot());
    CHECK(restored.state().members == pair.state().members);
    CHECK(restored.state().disputed_author && restored.state().conflict());
    rejected([&] { restored.invite(a.get(), 1); });
  }
  auto trusted = pair.configure(a.get(), only_a).admit(a.get(), d.get(), invite);
  auto discarded_policy = pair.admit(b.get(), c.get(), Invitation::read(pair.invite(b.get(), 1), 1)).configure(c.get(), only_c);
  for (const auto &result : {trusted.merge(bob, discarded_policy.snapshot()), discarded_policy.merge(alice, trusted.snapshot())}) {
    auto restored = Household::restore(result.snapshot());
    CHECK(restored.state().members.contains(dan) && !restored.state().members.contains(charlie));
    CHECK(restored.state().policy.join == "ask" && !restored.state().conflict());
  }
  auto no_admin = left.merge(bob, common.rotate(b.get(), alice).snapshot());
  CHECK(no_admin.state().conflict() && !no_admin.state().members.contains(alice));
  rejected([&] { no_admin.invite(b.get(), 1); });
  auto late = common.admit(a.get(), d.get(), invite).configure(d.get(), {Management::create("restricted",{dan}),"ask",""});
  auto discarded = left.merge(bob, late.snapshot());
  CHECK(!discarded.state().members.contains(dan) && !discarded.state().conflict());
  CHECK(discarded.state().policy.management.allows(alice));
  std::puts("PASS policy proofs, downgrade rejection, concurrent administrators, voting and restart");
}

// The version that every PC should have travels like every other change.
void updates() {
  auto a = generate_key(), b = generate_key(), c = generate_key();
  const auto alice = device_id(a.get()), bob = device_id(b.get());
  const Version one{std::string(64, 'A'), 7, 1798000000}, two{std::string(64, 'B'), 0x40000001, 1798000001}, three{std::string(64, 'C'), 1, 1798000002};
  auto first = Household::create(a.get(), 7);
  CHECK(first.state().update_id.empty());
  auto both = first.admit(a.get(), b.get(), Invitation::read(first.invite(a.get(), 1), 1));
  // Any member of an open Hive, and nobody else. It also reaches PCs that were off, and survives a restart.
  auto wanted = both.update(b.get(), one);
  CHECK(wanted.state().update == one && !wanted.state().update_id.empty());
  rejected([&] { both.update(c.get(), one); });
  CHECK(both.merge(bob, wanted.snapshot()).state().update == one && Household::restore(wanted.snapshot()).state().update == one);
  // Going back is a wish of its own, not the old one again.
  auto forth = wanted.update(a.get(), two), back = forth.update(a.get(), one);
  CHECK(forth.state().update == two && back.state().update == one && back.state().update_id != wanted.state().update_id);
  CHECK(Household::restore(back.snapshot()).state().update_id == back.state().update_id);
  // Two at the same time: every PC picks the same one, whichever it heard of first.
  auto left = wanted.update(a.get(), two), right = wanted.update(b.get(), three);
  const auto seen = left.merge(bob, right.snapshot()), other = right.merge(alice, left.snapshot());
  CHECK(seen.state().update_id == other.state().update_id && (seen.state().update == two || seen.state().update == three));
  // Someone who replaces the invitation meanwhile doesn't lose it.
  CHECK(wanted.merge(alice, both.rotate(a.get()).snapshot()).state().update == one);
  // It needs the same rights as every other change to the Hive.
  HivePolicy policy;
  policy.management = Management::create("restricted", {alice}, "secret");
  auto strict = both.configure(a.get(), policy);
  rejected([&] { strict.update(b.get(), one); });
  rejected([&] { strict.update(a.get(), one); });
  CHECK(strict.update(a.get(), one, "secret").state().update == one);
  // Nobody gets around new rules by pretending not to know them. That would also undo an update that closes a hole.
  CHECK(strict.merge(bob, wanted.snapshot()).state().update_id.empty());
  auto agreed = strict.update(a.get(), two, "secret");
  CHECK(agreed.merge(bob, wanted.update(b.get(), three).update(b.get(), one).snapshot()).state().update == two);
  // Nor by having been removed. What a PC asked for before that, and everyone knew, still counts.
  auto without = both.rotate(a.get(), bob);
  auto late = both.merge(bob, wanted.snapshot()).merge(alice, without.snapshot());
  CHECK(late.state().removed.contains(bob) && late.state().update_id.empty());
  CHECK(wanted.rotate(a.get(), bob).state().update == one);
  auto forged = wanted.snapshot();
  forged["changes"].back()["body"]["data"]["version"]["list"] = two.list;
  rejected([&] { Household::restore(forged); });
  for (const auto &bad : {Json{{"list","A"},{"features",1},{"built",1}}, Json{{"list",one.list},{"features",-1},{"built",1}}, Json{{"list",one.list},{"features",1}}})
    rejected([&] { Version::read(bad); });
  // The invitation says what its own file brings, whatever the Hive began with.
  auto file = Invitation::read(wanted.invite(a.get(), 1, {}, 3), 1);
  CHECK(file.features == 3 && wanted.admit(a.get(), c.get(), file).state().members.size() == 3);
  std::puts("PASS the version every PC should have: rights, offline PCs, going back, two at once and forgery");
}

// A member can branch off as often as it likes. That must never keep the others from talking to each other or from removing it.
void crowded() {
  const auto a = generate_key(), b = generate_key(), c = generate_key(), d = generate_key(), e = generate_key();
  const auto alice = device_id(a.get()), bob = device_id(b.get()), carol = device_id(e.get());
  auto initial = Household::create(a.get(), 3);
  const auto first = Invitation::read(initial.invite(a.get(), 1), 1);
  auto owner = initial.admit(a.get(), b.get(), first).admit(a.get(), e.get(), first);
  const auto base = owner;
  const auto invite = Invitation::read(base.invite(a.get(), 1), 1);
  auto other = owner;
  for (int i = 0; i < 135; ++i) {
    const auto stranger = generate_key();
    const auto branch = base.admit(b.get(), stranger.get(), invite);
    for (const auto *late : {c.get(), d.get()}) {
      const auto one = branch.admit(b.get(), const_cast<EVP_PKEY *>(late), invite);
      owner = owner.merge(bob, one.snapshot(owner.heads()), one.heads());
    }
  }
  CHECK(owner.heads().size() > 256);
  other = other.merge(alice, owner.snapshot(), owner.heads());
  CHECK(other.heads() == owner.heads());
  owner = owner.rotate(a.get(), bob);
  other = other.merge(alice, owner.snapshot(other.heads()), owner.heads());
  CHECK(!other.state().members.contains(bob) && other.state().members.contains(carol) && other.heads().size() == 1);
  CHECK(Household::restore(other.snapshot()).state().members == other.state().members);
}

int main() try {
  crowded();
  auto key = generate_key();
  auto other = generate_key();
  auto public_key = read_public(public_pem(key.get()));
  auto restored = read_key(private_pem(key.get()));
  const auto first = certificate(key.get()), second = certificate(restored.get());
  CHECK(X509_cmp(first.get(), second.get()) != 0);
  CHECK(device_id(X509_get0_pubkey(first.get())) == device_id(X509_get0_pubkey(second.get())));
  CHECK(device_id(restored.get()) == device_id(public_key.get()));
  CHECK(device_id(other.get()) != device_id(key.get()));
  auto signature = sign(key.get(), "household");
  CHECK(verify(public_key.get(), "household", signature));
  CHECK(!verify(other.get(), "household", signature));
  CHECK(!verify(public_key.get(), "changed", signature));
  CHECK(!verify(public_key.get(), "household", "zz"));
  CHECK(random_secret() != random_secret());
  std::puts("PASS renewal, distinct devices, signed records");
  membership();
  updates();
  offline_recovery();
  management();
  return 0;
} catch (const std::exception &e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
