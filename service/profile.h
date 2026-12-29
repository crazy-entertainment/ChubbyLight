#pragma once
#include "household.h"
#include <filesystem>
#include <optional>

namespace chubby {
  // The identity belongs to the PC, so it can be reached before anyone signs in. Until this version it lay in the folder of
  // the Windows user who set ChubbyLight up, and Setup still creates it there. The PC takes it over once and that user becomes
  // its owner.
  void take_over(const std::filesystem::path &user, const std::filesystem::path &pc);

  // One local writer per installation, including during prepare and recovery.
  class Profile {
  public:
    explicit Profile(const std::filesystem::path &directory);
    Profile(const Profile &) = delete;
    Profile &operator=(const Profile &) = delete;
    ~Profile();
    std::optional<Json> load() const;
    void save(const Json &value) const;
    bool privacy_marker() const;
    void set_privacy_marker(bool enabled) const;
  private:
    std::filesystem::path file;
    void *lock;
  };
}
