#include "profile.h"
#include "windows_service.h"
#include <windows.h>
#include <dpapi.h>
#include <fstream>

namespace chubby {
  namespace {
    struct Blob : DATA_BLOB {
      Blob() : DATA_BLOB{} {}
      ~Blob() {
        if (pbData) {
          SecureZeroMemory(pbData, cbData);
          LocalFree(pbData);
        }
      }
    };
    struct Buffer {
      std::string bytes;
      ~Buffer() { SecureZeroMemory(bytes.data(), bytes.size()); }
      DATA_BLOB view() { return {static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE *>(bytes.data())}; }
    };
  }

  Profile::Profile(const std::filesystem::path &directory) : file(directory / L"profile.bin") {
    require(directory.is_absolute());
    std::filesystem::create_directories(directory);
    require(!(GetFileAttributesW(directory.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT));
    lock = CreateFileW((directory / L"profile.lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE) throw std::runtime_error("Profile already in use or inaccessible");
  }

  Profile::~Profile() { CloseHandle(lock); }

  // An empty marker can only restrict access if the encrypted profile cannot be replaced.
  bool Profile::privacy_marker() const {
    return std::filesystem::exists(file.parent_path() / L"privacy.pending");
  }

  void Profile::set_privacy_marker(bool enabled) const {
    const auto path = file.parent_path() / L"privacy.pending";
    if (enabled) {
      require(CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS);
    } else {
      require(RemoveDirectoryW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND);
    }
  }

  std::optional<Json> Profile::load() const {
    if (!std::filesystem::exists(file)) return std::nullopt;
    auto size = std::filesystem::file_size(file);
    require(size && size <= 5 * 1024 * 1024);
    std::ifstream input(file, std::ios::binary);
    Buffer data{std::string(static_cast<size_t>(size), '\0')};
    require(bool(input.read(data.bytes.data(), static_cast<std::streamsize>(size))));
    auto encrypted = data.view();
    Blob clear;
    require(CryptUnprotectData(&encrypted, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &clear));
    return parse_record({reinterpret_cast<const char *>(clear.pbData), clear.cbData});
  }

  void take_over(const std::filesystem::path &user, const std::filesystem::path &pc) {
    std::optional<Json> old;
    bool privacy = false;
    {
      const AsUser rights(user_token());
      if (!std::filesystem::exists(user / L"profile.bin")) return;
      const Profile profile(user);
      old = profile.load();
      privacy = profile.privacy_marker();
    }
    const Profile profile(pc);
    if (const auto token = user_token()) set_owner(pc, user_id(token.get()));
    if (privacy) profile.set_privacy_marker(true);
    profile.save(old.value());
    require(profile.load() == old);
    // Any program of this user can read what lies there.
    const AsUser rights(user_token());
    std::error_code ignored;
    for (int i = 0; i < 40 && std::filesystem::exists(user / L"profile.bin", ignored); ++i, Sleep(50)) std::filesystem::remove(user / L"profile.bin", ignored);
    for (const auto &rest : {user / L"privacy.pending", user}) std::filesystem::remove(rest, ignored);
  }

  void Profile::save(const Json &value) const {
    Buffer data{value.dump()};
    require(data.bytes.size() <= 4 * 1024 * 1024);
    auto clear = data.view();
    Blob encrypted;
    require(CryptProtectData(&clear, L"ChubbyLight", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted));
    auto temp = file;
    temp += "." + random_secret() + ".tmp";
    HANDLE writer = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (writer == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create profile");
    DWORD written = 0;
    bool ok = WriteFile(writer, encrypted.pbData, encrypted.cbData, &written, nullptr) &&
              written == encrypted.cbData && FlushFileBuffers(writer);
    if (!CloseHandle(writer) || !ok ||
        !MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      DeleteFileW(temp.c_str());
      throw std::runtime_error("Cannot save profile");
    }
  }
}
