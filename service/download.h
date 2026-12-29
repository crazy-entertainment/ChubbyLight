#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace chubby {
  // A page for the browser of a new PC, with ChubbyLight.exe to download. It runs with the rights of the user, only while someone adds a PC. Browsers
  // warn about an encrypted page without an official certificate, so this one isn't encrypted and there is nothing secret in the file. The features of
  // this PC can lie beside it, as "features.exe". Setup of the new PC takes what it needs from there and checks our signature on it.
  // Tells its port as soon as anyone can open it, and stays until "wait" returns.
  void offer_download(const std::filesystem::path &file, const std::string &name, const std::string &address, std::uint16_t port,
                      const std::function<void(std::uint16_t)> &ready, const std::function<void()> &wait);
}
