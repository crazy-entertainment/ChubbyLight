#include "welcome.h"
#include "version.h"
#include <openssl/crypto.h>
#include <fstream>
#include <thread>

namespace chubby {
  using namespace std::chrono_literals;

  std::string Welcome::open(Json file, bool phone) {
    std::lock_guard lock(mutex);
    invitation = std::move(file);
    code = phone ? random_digits(8) : "";
    now = "open";
    until = Clock::now() + lasts;
    guests.clear();
    tries = 0;
    page = 0;
    return code;
  }

  void Welcome::close() {
    std::lock_guard lock(mutex);
    invitation = nullptr;
    now.clear();
    guests.clear();
  }

  std::string Welcome::state() const {
    std::lock_guard lock(mutex);
    return now == "open" && Clock::now() >= until ? "over" : now;
  }

  Json Welcome::knocking() {
    std::lock_guard lock(mutex);
    // Whoever still waits asks every second.
    std::erase_if(guests, [](const auto &guest) { return Clock::now() - guest.seen > 8s; });
    auto list = Json::array();
    for (const auto &guest : guests) if (guest.answer.empty()) list.push_back({{"id",guest.peer},{"name",guest.name}});
    return list;
  }

  // False if nobody with this key waits for an answer any more.
  bool Welcome::decide(const std::string &peer, bool yes) {
    std::lock_guard lock(mutex);
    const auto guest = std::ranges::find(guests, peer, &Guest::peer);
    if (now != "open" || Clock::now() >= until || guest == guests.end() || !guest->answer.empty() || Clock::now() - guest->seen > 8s) return false;
    guest->answer = yes ? "yes" : "no";
    return true;
  }

  void Welcome::serves(std::uint16_t port) {
    std::lock_guard lock(mutex);
    page = port;
  }

  Json Welcome::answer(const std::string &peer, const Json &request) {
    std::lock_guard lock(mutex);
    if (now != "open" || Clock::now() >= until) return {{"ok",false}};
    const auto welcome = [&]() -> Json {
      now = "used";
      Json reply = {{"ok",true},{"invitation",std::exchange(invitation, nullptr)}};
      if (page) reply["page"] = page;
      return reply;
    };
    if (!code.empty()) {
      const auto &given = request.at("code").get_ref<const std::string &>();
      if (given.size() == code.size() && CRYPTO_memcmp(given.data(), code.data(), code.size()) == 0) return welcome();
      // Eight digits are enough, because nobody gets to try many.
      if (++tries == 5) {
        now = "blocked";
        invitation = nullptr;
      }
      return {{"ok",false},{"wrong",true}};
    }
    const auto &name = request.at("name").get_ref<const std::string &>();
    auto guest = std::ranges::find(guests, peer, &Guest::peer);
    if (guest == guests.end()) {
      if (guests.size() >= 4 || !presentable(name)) return {{"ok",false}};
      guest = guests.insert(guest, {peer, name});
    }
    guest->seen = Clock::now();
    if (guest->answer == "yes") return welcome();
    if (guest->answer == "no") {
      guests.erase(guest);  // It may ask again, and then someone here decides anew.
      return {{"ok",false},{"refused",true}};
    }
    return {{"ok",true},{"wait",true}};
  }

  Parcel Parcel::read(const std::filesystem::path &file) {
    std::ifstream input(file, std::ios::binary);
    const auto data = parse_record(std::string(std::istreambuf_iterator<char>(input), {}));
    // Whoever can change what is sent in this network could write anything here, and the root names a folder.
    Parcel parcel{data.at("welcome"), data.at("name"), data.at("root")};
    require(valid_id(parcel.pc) && valid_id(parcel.root) && presentable(parcel.name));
    return parcel;
  }

  Fetched fetch_invitation(Transport &network, const std::filesystem::path &file, const std::string &name, std::uint16_t search, std::string &page) {
    const auto [pc, host, root] = Parcel::read(file);
    std::optional<Endpoint> there;
    const auto end = std::chrono::steady_clock::now() + Welcome::lasts;
    for (int missed = 0; missed < 5 && std::chrono::steady_clock::now() < end; std::this_thread::sleep_for(700ms)) {
      // It can answer in several networks, and one of them may be a dead end.
      const auto ways = there ? std::vector{*there} : network.discover(search);
      there.reset();
      for (const auto &way : ways) {
        if (way.id != pc) continue;
        Json reply;
        try { reply = network.request(way, pc, {{"op","welcome"},{"name",name}}); }
        catch (const std::exception &) { continue; }
        if (reply.at("ok") != true) return reply.value("refused",false) ? Fetched::refused : Fetched::closed;
        if (reply.contains("invitation")) {
          const auto invite = Invitation::read(reply.at("invitation"), release);
          require(invite.root == root && invite.issuer == pc);
          if (const auto port = reply.value("page", 0u); port && port <= 65535) page = "http://" + way.address + ":" + std::to_string(port) + "/";
          std::ofstream output(file, std::ios::binary | std::ios::trunc);
          require(bool(output << reply.at("invitation").dump() << std::flush));
          return Fetched::yes;
        }
        there = way;
        break;
      }
      missed = there ? 0 : missed + 1;
    }
    return Fetched::unreachable;
  }
}
