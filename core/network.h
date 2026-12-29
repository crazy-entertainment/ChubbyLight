#pragma once
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace chubby {
  // Like Sunshine, ChubbyLight listens everywhere and leaves the way to another PC to Windows. Only this file knows about networks.
  // Addresses are plain numbers, 192.168.1.2 is 0xC0A80102.
  struct LocalNetwork {
    std::uint32_t address, mask;
    constexpr bool holds(std::uint32_t other) const { return !((address ^ other) & mask); }
    // A call to this address reaches everyone in the network.
    constexpr std::uint32_t everyone() const { return address | ~mask; }
  };

  // Whether this is an address inside of a house, and not one on the internet.
  constexpr bool is_private(std::uint32_t address) { return (address >> 24) == 10 || (address >> 20) == 0xac1 || (address >> 16) == 0xc0a8; }

  // The range Tailscale takes its addresses from. Some internet providers use it as well, so that alone says nothing: the network card has to be Tailscale's.
  constexpr bool is_tailscale(std::uint32_t address) { return (address >> 22) == 0x191; }

  inline std::string dotted(std::uint32_t address) { return std::format("{}.{}.{}.{}", address >> 24, address >> 16 & 255, address >> 8 & 255, address & 255); }

  // The networks with private addresses this PC is in, by cable or Wi-Fi, and Tailscale's, which is the only way from outside.
  std::vector<LocalNetwork> local_networks();
  // Those of them from which another PC may knock, see below. First the ones of the house, then a hotspot of this PC.
  std::vector<LocalNetwork> open_networks();
  // The network cards behind the first ones, by the numbers they were made with, such as "0A1B2C3D4E5F". Such a card can wake its PC.
  std::vector<std::string> own_cards();
  // Whether a PC with this address may knock. It has to be in a network that is marked as private in Windows, or in one this PC
  // offers itself, such as a hotspot. In a cafe nobody may. Two networks can use the same addresses, so a connection also says
  // which address of this PC it came to. Without that it only counts as a call from home, never through Tailscale. Who gets in is up
  // to the keys of the Hive.
  bool may_call(std::uint32_t address, std::uint32_t here = 0);
  // Why nobody at home can knock right now: "none" without a network there, "public" if Windows marks it so, or nothing.
  std::string closed();
}
