#include "management.h"
#include "identity.h"
#include <cstdio>
#include <stdexcept>

using namespace chubby;
using Json = nlohmann::json;

#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed: " #test); } while (0)

static void rejected(auto fn) {
  try { fn(); }
  catch (const std::exception &) { return; }
  throw std::runtime_error("Accepted invalid policy or proof");
}

int main() try {
  const auto alice = device_id(generate_key().get()), bob = device_id(generate_key().get());
  const auto secret = random_secret() + "\U0001F680";
  const std::string payload = "change in this household";
  Management open;
  CHECK(Management::create("open").json() == open.json());
  CHECK(open.allows(alice) && open.allows(bob) && !open.allows("invalid"));
  CHECK(open.prove(bob, payload).empty() && open.verify(bob, payload, ""));
  CHECK(!open.verify(bob, payload, "unused") && !open.verify(bob, "", ""));
  const auto restricted = Management::create("restricted", {alice});
  CHECK(restricted.allows(alice) && !restricted.allows(bob));
  CHECK(restricted.prove(alice, payload).empty() && restricted.verify(alice, payload, ""));
  CHECK(!restricted.verify(bob, payload, ""));
  rejected([&] { restricted.prove(bob, payload); });
  std::puts("PASS Open and Restricted membership rules");

  const auto encoded = Management::create("protected", {}, secret).json().dump();
  CHECK(encoded.find(secret) == std::string::npos && encoded.find("PRIVATE KEY") == std::string::npos);
  const auto locked = Management::read(Json::parse(encoded));
  auto proof = locked.prove(alice, payload, secret);
  CHECK(!proof.empty() && locked.verify(alice, payload, proof));
  CHECK(!locked.verify(alice, "other", proof) && !locked.verify(bob, payload, proof));
  CHECK(!locked.verify(alice, payload, "") && !locked.verify(alice, payload, proof.substr(2)));
  CHECK(locked.verify(bob, payload, locked.prove(bob, payload, secret)));
  rejected([&] { locked.prove(alice, payload); });
  rejected([&] { locked.prove(alice, payload, random_secret()); });
  rejected([&] { locked.prove(alice, payload, std::string(1023, 'a') + "\U0001F680"); });
  rejected([&] { locked.prove(alice, payload, "\xed\xa0\x80"); });
  std::puts("PASS Protected key reload, error handling and bound proof");

  auto changed = locked.json();
  changed["mode"] = "restricted";
  changed["admins"] = Json::array({alice});
  auto narrowed = Management::read(changed);
  CHECK(!narrowed.verify(alice, payload, proof));
  const auto combined = Management::create("restricted", {alice}, secret);
  CHECK(combined.verify(alice, payload, combined.prove(alice, payload, secret)));
  CHECK(!combined.verify(alice, payload, proof));
  rejected([&] { combined.prove(bob, payload, secret); });
  rejected([&] { combined.prove(alice, payload, ""); });
  changed["publicKey"] = combined.json().at("publicKey");
  rejected([&] { Management::read(changed).prove(alice, payload, secret); });
  std::puts("PASS Restricted plus password, wrong administrator, policy and key binding");

  rejected([&] { Management::create("unknown"); });
  rejected([&] { Management::create("protected"); });
  rejected([&] { Management::create("restricted"); });
  rejected([&] { Management::create("open", {alice}); });
  rejected([&] { Management::create("restricted", {"x"}); });
  auto invalid = [&](const char *name, Json value) {
    auto data = locked.json();
    data[name] = value;
    rejected([&] { Management::read(data); });
  };
  invalid("extra", true);
  invalid("mode", "open");
  invalid("admins", Json::object());
  invalid("publicKey", "");
  invalid("publicKey", "bad");
  invalid("lockedKey", "");
  invalid("lockedKey", "bad!");
  invalid("lockedKey", std::string(688,'A'));
  invalid("lockedKey", locked.json().at("lockedKey").get<std::string>() + "AAAA");
  auto data = restricted.json();
  data["admins"] = Json::array({alice, alice});
  rejected([&] { Management::read(data); });
  data["admins"] = Json::array({std::string(64,'F'), std::string(64,'1')});
  rejected([&] { Management::read(data); });
  std::puts("PASS malformed and ambiguous policy shapes rejected");
  return 0;
} catch (const std::exception &error) {
  std::fprintf(stderr, "%s\n", error.what());
  return 1;
}
