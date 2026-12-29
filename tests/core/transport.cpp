#include <winsock2.h>
#include "check.h"
#include "network.h"
#include "transport.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>

using namespace chubby;
using namespace std::chrono_literals;


sockaddr_in loopback(uint16_t port) {
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  local.sin_port = htons(port);
  return local;
}

uint16_t bind_local(SOCKET sock) {
  auto local = loopback(0);
  int size = sizeof(local);
  auto addr = reinterpret_cast<sockaddr *>(&local);
  CHECK(sock != INVALID_SOCKET && bind(sock, addr, size) == 0 && getsockname(sock, addr, &size) == 0);
  return ntohs(local.sin_port);
}

SOCKET stalled_client(uint16_t port) {
  SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  auto local = loopback(port);
  CHECK(connect(sock, reinterpret_cast<sockaddr *>(&local), sizeof(local)) == 0);
  return sock;
}

int main() try {
  auto a = generate_key(), b = generate_key(), other = generate_key();
  auto alice = device_id(a.get()), bob = device_id(b.get());
  const auto home = Household::create(a.get(), 3);
  std::atomic<int> seen = 0;
  auto handler = [&](EVP_PKEY *key, const Json &request) -> Json {
    ++seen;
    CHECK(device_id(key) == bob);
    if (request.contains("join"))
      return home.admit(a.get(), key, Invitation::read(request.at("join"), 1)).snapshot();
    if (request.contains("deny")) throw std::invalid_argument("Denied");
    return {{"response", request}};
  };
  const std::string local = "127.0.0.1";
  Transport client(b.get(), local, 0, 0, [](EVP_PKEY *key, const Json &) -> Json {
    return {{"peer", device_id(key)}};
  });
  SOCKET udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  auto discoveryPort = bind_local(udp);
  closesocket(udp);
  Transport server(a.get(), local, 0, discoveryPort, handler);
  Transport setup(b.get(), local, server.port(), discoveryPort, {});
  CHECK(setup.port() == 0);
  auto results = setup.discover(discoveryPort);
  CHECK(results.size() == 1 && results[0].port == server.port() && results[0].id == alice);
  const auto &endpoint = results[0];
  Json body = {{"status", "hello"}};
  rejected([&] { client.request(endpoint, device_id(other.get()), body); });
  rejected([&] { client.request(endpoint, "", body); });
  CHECK(seen == 0);
  CHECK(client.request(endpoint, alice, body).at("response") == body && seen == 1);
  rejected([&] { client.request(endpoint, alice, {{"deny", true}}); });
  CHECK(seen == 2);
  rejected([&] { client.request(endpoint, alice, {{"payload", std::string(4 * 1024 * 1024, 'x')}}); });
  CHECK(seen == 2);
  CHECK(client.request(endpoint, alice, body).at("response") == body && seen == 3);
  std::puts("PASS discovery, mutual TLS, pin before request, oversized frame, recovery after refusal");
  // Only this PC's own network counts. Any other address is refused before a connection is even tried.
  auto outside = [&](Transport &from, const char *address) {
    const auto start = std::chrono::steady_clock::now();
    rejected([&] { from.request({address, server.port(), alice}, alice, body); });
    CHECK(std::chrono::steady_clock::now() - start < 500ms);
  };
  outside(client, "203.0.113.2");
  outside(client, "192.168.1.1");
  // One that another PC has named may be elsewhere in the house, but nowhere else.
  CHECK(is_private(0xC0A80102) && is_private(0x0A000001) && is_private(0xAC1F0001) && !is_private(0xAC200001) && !is_private(0xCB007102) && !is_private(0x7F000001));
  Transport anywhere(b.get(), "0.0.0.0", 0, 0, {});
  for (const char *address : {"203.0.113.2", "127.0.0.1", "169.254.1.1"}) {
    const auto start = std::chrono::steady_clock::now();
    rejected([&] { anywhere.request({address, server.port(), alice, true}, alice, body); });
    CHECK(std::chrono::steady_clock::now() - start < 500ms);
  }
  // Tailscale's range is 100.64.0.0 to 100.127.255.255. It only counts behind Tailscale's own card, so without one nothing there is asked.
  CHECK(is_tailscale(0x64400001) && is_tailscale(0x647FFFFF) && !is_tailscale(0x643FFFFF) && !is_tailscale(0x64800000) && !is_private(0x64400001));
  constexpr LocalNetwork house{0xC0A80701, 0xFFFFFF00}, wide{0xAC141009, 0xFFFFF000};  // 192.168.7.1 and 172.20.16.9
  CHECK(house.holds(0xC0A807C8) && !house.holds(0xC0A808C8) && house.everyone() == 0xC0A807FF);
  CHECK(wide.holds(0xAC141F01) && !wide.holds(0xAC142001) && wide.everyone() == 0xAC141FFF);
  CHECK(!may_call(0xCB007102) && !may_call(0x7F000001));  // 203.0.113.2, and this PC on loopback
  {
    Transport household(b.get(), "0.0.0.0", 0, 0, {});
    outside(household, "203.0.113.2");
    outside(household, "127.0.0.1");
    const auto networks = local_networks();
    const bool tailscale = std::ranges::any_of(networks, [](const auto &network) { return is_tailscale(network.address); });
    if (!tailscale) outside(household, "100.64.0.1");
    // On a public Wi-Fi with such addresses nobody may search for this PC, even while Tailscale is on.
    CHECK(!may_call(0x64400001) && !may_call(0x64400001, 0xC0A80102));
    for (const auto &network : networks) if (is_tailscale(network.address)) CHECK(may_call(0x64400001, network.address) && !network.holds(0xC0A80102));
    // What Moonlight sends as well: six times FF, then the card sixteen times. It goes to everyone, so this PC hears it, too.
    if (const auto at_home = std::ranges::find_if(networks, [](const auto &network) { return is_private(network.address); }); at_home != networks.end()) {
      SOCKET ear = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
      sockaddr_in here{.sin_family = AF_INET, .sin_port = htons(9)};
      here.sin_addr.s_addr = htonl(at_home->address);
      DWORD patience = 2000;
      setsockopt(ear, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char *>(&patience), sizeof(patience));
      if (bind(ear, reinterpret_cast<sockaddr *>(&here), sizeof(here)) == 0) {
        Transport::wake("0A1B2C3D4E5F");
        char heard[200];
        const int size = recv(ear, heard, sizeof(heard), 0);
        std::string wanted(6, '\xff');
        for (int i = 0; i < 16; ++i) wanted += "\x0A\x1B\x2C\x3D\x4E\x5F";
        CHECK(size == 102 && std::string(heard, 102) == wanted);
      }
      closesocket(ear);
      for (const auto &card : own_cards()) CHECK(card.size() == 12);
      CHECK(!own_cards().empty());
    }
    rejected([] { Transport::wake("0A1B"); });
    const auto open = open_networks();
    const auto at_home = [](const auto &network) { return is_private(network.address); };
    CHECK(closed() == (std::ranges::any_of(open, at_home) ? "" : std::ranges::any_of(networks, at_home) ? "public" : "none"));
    for (const auto &[text, number] : {std::pair{"192.168.255.254", 0xC0A8FFFEu}, {"10.255.255.254", 0x0AFFFFFEu}})
      if (std::ranges::none_of(networks, [&](const auto &network) { return network.holds(number); })) outside(household, text);
  }
  std::puts("PASS addresses outside the own network are refused without connecting");
  const auto file = home.invite(a.get(), 1);
  auto response = setup.request(endpoint, alice, {{"join", file}});
  auto joined = Household::join(Invitation::read(file, 1), alice, bob, response);
  CHECK(joined.state().members.size() == 2);
  CHECK(server.request({"127.0.0.1", client.port(), bob}, bob, body).at("peer") == alice);
  std::puts("PASS outgoing-only enrollment on occupied ports and reverse connection after installation");

  using Clock = std::chrono::steady_clock;
  SOCKET idle = stalled_client(server.port());
  SOCKET silent = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  auto port = bind_local(silent);
  CHECK(listen(silent, 1) == 0);
  auto start = Clock::now();
  rejected([&] { client.request({"127.0.0.1", port, alice}, alice, body); });
  CHECK(Clock::now() - start >= 4500ms && Clock::now() - start < 8s);
  closesocket(silent);
  DWORD wait = 1500;
  CHECK(setsockopt(idle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char *>(&wait), sizeof(wait)) == 0);
  char c;
  int count = recv(idle, &c, 1, 0);
  CHECK(count == 0 || (count == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET));
  closesocket(idle);
  CHECK(client.request(endpoint, alice, body).at("response") == body);
  {
    Transport renewed(a.get(), local, 0, 0, handler);
    idle = stalled_client(renewed.port());
    CHECK(client.request({"127.0.0.1", renewed.port(), alice}, alice, body).at("response") == body);
    start = Clock::now();
  }
  CHECK(Clock::now() - start < 2s);
  closesocket(idle);
  std::puts("PASS mutual deadlines, stable pin on renewal, shutdown with idle handshake");
  {
    std::atomic<int> steps = 0;
    Transport watched(a.get(), local, 0, 0, [&](EVP_PKEY *key, const Json &request) -> Json {
      CHECK(device_id(key) == bob && request.at("op") == "activity");
      if (++steps == 1) return {{"ok",true},{"mouseBy","Phone"},{"at",{100,200}}};
      if (steps == 2) return {{"ok",true},{"typingBy","Studio"}};
      return {{"ok",false}};
    });
    std::vector<Json> updates;
    client.follow({local,watched.port(),alice}, {{"op","activity"}}, {}, [&](const Json &now) { updates.push_back(now); });
    CHECK(steps == 3 && updates.size() == 2 && updates[0].at("mouseBy") == "Phone");
    CHECK(!updates[1].contains("mouseBy") && updates[1].at("typingBy") == "Studio");
    std::puts("PASS activity updates share one connection and end when permission ends");
  }
  {
    // One PC that keeps everything open must leave room for the others.
    std::atomic<int> number = 0;
    Transport busy(a.get(), local, 0, 0, [&](EVP_PKEY *, const Json &) -> Json { return {{"ok",true},{"number",++number}}; });
    const Endpoint to{local, busy.port(), alice};
    const auto third = generate_key();
    Transport neighbour(third.get(), local, 0, 0, {});
    std::atomic<int> open = 0;
    const auto hold = [&](Transport &from, std::stop_token stop, std::atomic<int> &reached) {
      int updates = 0;
      try { from.follow(to, {{"op","activity"}}, stop, [&](const Json &) { if (++updates == 3) ++reached; }); }
      catch (const std::exception &) { /* It ended. */ }
    };
    std::vector<std::jthread> greedy;
    for (int i = 0; i < 30; ++i) greedy.emplace_back([&](std::stop_token stop) { hold(client, stop, open); });
    std::this_thread::sleep_for(2500ms);
    CHECK(open == 24);
    std::atomic<int> guest = 0;
    std::jthread polite([&](std::stop_token stop) { hold(neighbour, stop, guest); });
    for (int i = 0; i < 40 && !guest; ++i) std::this_thread::sleep_for(100ms);
    CHECK(guest == 1);
    std::puts("PASS one PC cannot take all channels from the others");
  }
  server.stop_listening();
  rejected([&] { client.request(endpoint, alice, body); });
  CHECK(server.request({"127.0.0.1", client.port(), bob}, bob, body).at("peer") == alice);
  std::puts("PASS listener stops before outbound cleanup");
  return 0;
} catch (const std::exception &e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
