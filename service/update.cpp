#include "update.h"
#include "features.h"
#include "version.h"
#include "windows_service.h"
#include "windows_session.h"
#include <vector>

namespace chubby {
  namespace fs = std::filesystem;

  static fs::path place(const fs::path &runtime) { return runtime.parent_path() / "ChubbyLight-update.exe"; }

  static LocalHandle open_file(const fs::path &file, DWORD access, DWORD how) {
    const auto raw = CreateFileW(file.c_str(), access, FILE_SHARE_READ, nullptr, how, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    require(raw != INVALID_HANDLE_VALUE);
    return LocalHandle(raw);
  }

  static void copy(HANDLE from, HANDLE to) {
    std::vector<char> buffer(1 << 20);
    uint64_t total = 0;
    for (DWORD count = 0, written = 0;;) {
      require(ReadFile(from, buffer.data(), DWORD(buffer.size()), &count, nullptr));
      if (!count) return;
      // Several times what it is today.
      require((total += count) < 2'000'000'000 && WriteFile(to, buffer.data(), count, &written, nullptr) && written == count);
    }
  }

  LocalHandle install_version(const fs::path &runtime, const fs::path &file, const Version &wanted, unsigned features, const std::wstring &owner,
                              const std::function<void()> &ready) {
    const auto name = runtime.parent_path().filename().wstring();
    const auto program = place(runtime);
    try {
      LocalHandle source;
      {
        const AsUser rights(user_token());
        source = open_file(file, GENERIC_READ, OPEN_EXISTING);
      }
      require(GetFileType(source.get()) == FILE_TYPE_DISK);  // Reading from a pipe might never end.
      copy(source.get(), open_file(program, GENERIC_WRITE, CREATE_ALWAYS).get());
      // From here on nobody can change it.
      const auto held = open_file(program, GENERIC_READ, OPEN_EXISTING);
      const auto selection = std::to_wstring(wanted.features);
      const auto answer = ask(runtime / "Runner.exe", L"--verify " + selection + L" \"" + program.wstring() + L"\"", 60000);
      require(answer.size() == 2 && read_version(answer.front()) == wanted);
      // One from before Host and Viewer could be left out always brings both, whatever the wish says about it.
      const bool chosen = std::stoul(answer.back().substr(1)) & roles;
      require((chosen ? wanted.features : wanted.features | roles) == features);
      ready();
      // Outside the program folder, which it is about to move.
      wchar_t system[MAX_PATH];
      require(GetSystemDirectoryW(system, MAX_PATH));
      auto command = L"\"" + program.wstring() + L"\" --install-system " + selection + L" " + name + L" " + owner;
      STARTUPINFOW start{sizeof(start)};
      PROCESS_INFORMATION child{};
      require(CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, system, &start, &child));
      CloseHandle(child.hThread);
      return LocalHandle(child.hProcess);
    } catch (const std::exception &) {
      clean_after_update(runtime);
      throw;
    }
  }

  void clean_after_update(const fs::path &runtime) {
    std::error_code ignored;
    fs::remove(place(runtime), ignored);
  }
}
