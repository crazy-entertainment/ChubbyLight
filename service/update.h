#pragma once
#include "household.h"
#include "local_pipe.h"
#include <filesystem>
#include <functional>
#include <string>

namespace chubby {
  // Installs a version that a program with the user's rights has fetched from another PC. It can be anything, so it only counts once
  // it lies where nobody else can change it, the installed version has recognised our signature on every file in it, and it
  // is exactly the one that the Hive asked for, with the features this PC has. "Ready" is called after that. The new version then stops this service,
  // takes its place and starts it again, or puts this one back, see packaging/windows_install.cpp. Returns that process.
  LocalHandle install_version(const std::filesystem::path &runtime, const std::filesystem::path &file, const Version &wanted, unsigned features,
                              const std::wstring &owner, const std::function<void()> &ready);
  // The file it was installed from can't delete itself.
  void clean_after_update(const std::filesystem::path &runtime);
}
