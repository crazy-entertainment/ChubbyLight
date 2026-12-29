#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netlistmgr.h>
#include <wrl/client.h>
#include "network.h"
#include <algorithm>
#include <chrono>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>

namespace chubby {
  namespace {
    struct Card : LocalNetwork {
      GUID id;
      bool router;
      std::string number;
    };
    // Tailscale's network card has the same ID on every PC.
    constexpr GUID tailscale{0x37217669, 0x42da, 0x4657, {0xa5, 0x5b, 0x0d, 0x99, 0x5d, 0x32, 0x82, 0x50}};

    std::vector<Card> cards() {
      ULONG size = 15000;
      std::vector<unsigned char> data;
      ULONG status;
      do {
        data.resize(size);
        status = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(data.data()), &size);
      } while (status == ERROR_BUFFER_OVERFLOW);
      if (status == ERROR_NO_DATA) return {};
      if (status != NO_ERROR) throw std::runtime_error("Cannot read the network cards");
      std::vector<Card> found;
      for (auto nic = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(data.data()); nic; nic = nic->Next) {
        MIB_IF_ROW2 row{};
        row.InterfaceLuid = nic->Luid;
        GUID id{};
        if (nic->OperStatus != IfOperStatusUp || GetIfEntry2(&row) != NO_ERROR || ConvertInterfaceLuidToGuid(&nic->Luid, &id) != NO_ERROR) continue;
        const bool outside = IsEqualGUID(id, tailscale);
        std::string number;
        if (nic->PhysicalAddressLength == 6) for (const auto byte : std::span(nic->PhysicalAddress, 6)) number += std::format("{:02X}", byte);
        // Virtual machines have networks of their own on this PC. A virtual card with a router can stand for the real one, though.
        if (!outside && ((nic->IfType != IF_TYPE_ETHERNET_CSMACD && nic->IfType != IF_TYPE_IEEE80211) ||
                         (!row.InterfaceAndOperStatusFlags.HardwareInterface && !nic->FirstGatewayAddress))) continue;
        for (auto entry = nic->FirstUnicastAddress; entry; entry = entry->Next) {
          const auto bits = entry->OnLinkPrefixLength;
          const auto ip = ntohl(reinterpret_cast<const sockaddr_in *>(entry->Address.lpSockaddr)->sin_addr.s_addr);
          if (entry->DadState != IpDadStatePreferred) continue;
          // Windows only knows its own address there, but everyone in Tailscale's range is behind that card.
          if (outside && is_tailscale(ip)) found.push_back({{ip, 0xffc00000u}, id, true, {}});
          else if (!outside && is_private(ip) && bits && bits < 31)
            found.push_back({{ip, 0xffffffffu << (32 - bits)}, id, nic->FirstGatewayAddress != nullptr, number});
        }
      }
      return found;
    }
  }

  // Windows lists each network it has a mark for. A hotspot of this PC isn't among them, and it has no router: that is this PC.
  std::vector<LocalNetwork> open_networks() {
    using Microsoft::WRL::ComPtr;
    const struct Com {
      const HRESULT ready = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      ~Com() { if (SUCCEEDED(ready)) CoUninitialize(); }
    } com;
    ComPtr<INetworkListManager> manager;
    ComPtr<IEnumNetworkConnections> connections;
    if (FAILED(CoCreateInstance(__uuidof(NetworkListManager), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&manager))) ||
        FAILED(manager->GetNetworkConnections(&connections))) throw std::runtime_error("Windows does not say which networks are private");
    auto known = cards();
    std::vector<LocalNetwork> open;
    for (ComPtr<INetworkConnection> connection; connections->Next(1, connection.ReleaseAndGetAddressOf(), nullptr) == S_OK;) {
      GUID id;
      ComPtr<INetwork> network;
      auto mark = NLM_NETWORK_CATEGORY_PUBLIC;
      if (FAILED(connection->GetAdapterId(&id))) throw std::runtime_error("Windows does not say which networks are private");
      if (SUCCEEDED(connection->GetNetwork(&network))) network->GetCategory(&mark);
      std::erase_if(known, [&](const Card &card) {
        if (!IsEqualGUID(card.id, id)) return false;
        if (mark == NLM_NETWORK_CATEGORY_PRIVATE) open.push_back(card);
        return true;
      });
    }
    for (const auto &card : known) if (!card.router) open.push_back(card);
    return open;
  }

  std::vector<LocalNetwork> local_networks() {
    const auto found = cards();
    return {found.begin(), found.end()};
  }

  std::vector<std::string> own_cards() {
    std::vector<std::string> numbers;
    // One card can have several addresses, and nobody takes more than eight cards.
    for (const auto &card : cards())
      if (!card.number.empty() && numbers.size() < 8 && std::ranges::find(numbers, card.number) == numbers.end()) numbers.push_back(card.number);
    return numbers;
  }

  // Nothing if Windows doesn't say. Then nobody gets in either.
  static std::optional<std::vector<LocalNetwork>> open_now() {
    // Asking Windows takes about ten milliseconds, and an opening stream comes with several calls.
    static std::mutex mutex;
    static std::optional<std::vector<LocalNetwork>> open;
    static std::chrono::steady_clock::time_point until;
    std::lock_guard lock(mutex);
    if (const auto now = std::chrono::steady_clock::now(); now >= until) try {
      open = open_networks();
      until = now + std::chrono::seconds(2);
    } catch (const std::exception &) { open.reset(); }
    return open;
  }

  std::string closed() {
    const auto home = [](const LocalNetwork &network) { return is_private(network.address); };
    const auto open = open_now();
    if (!open || std::ranges::any_of(*open, home)) return {};
    try { return std::ranges::any_of(local_networks(), home) ? "public" : "none"; }
    catch (const std::exception &) { return {}; }  // The cards are changing. The next look tells.
  }

  bool may_call(std::uint32_t address, std::uint32_t here) {
    const auto open = open_now();
    return open && std::ranges::any_of(*open, [&](const auto &network) { return network.holds(address) && (here ? network.address == here : is_private(network.address)); });
  }
}
