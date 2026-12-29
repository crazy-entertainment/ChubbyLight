#include "local_pipe.h"
#include "windows_session.h"
#include <aclapi.h>
#include <sddl.h>
#include <stdexcept>

namespace chubby {
  // Only an administrator and Windows itself can create something below this prefix. Otherwise another user could take the name of the service first.
  static std::wstring pipe_name(const std::wstring &name) {
    return (name.starts_with(L"Control.") ? LR"(\\.\pipe\ProtectedPrefix\Administrators\ChubbyLight.)" : LR"(\\.\pipe\ChubbyLight.)") + name;
  }
  constexpr DWORD caller = FILE_GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES;

  // A read may wait for hours. Overlapped calls keep it from holding up a write on the same pipe.
  template<class Call>
  bool LocalPipe::finish(DWORD &count, DWORD timeout, Call call) {
    LocalHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    OVERLAPPED io{};
    io.hEvent = event.get();
    if (!event || !stopped || WaitForSingleObject(stopped.get(), 0) == WAIT_OBJECT_0) return false;
    if (!call(&io)) {
      const auto error = GetLastError();
      if (error == ERROR_PIPE_CONNECTED) return true;
      if (error != ERROR_IO_PENDING) return false;
      const HANDLE waits[] = {event.get(), stopped.get(), closing};
      if (WaitForMultipleObjects(closing ? 3 : 2, waits, FALSE, timeout) != WAIT_OBJECT_0) CancelIoEx(pipe.get(), &io);
    }
    return GetOverlappedResult(pipe.get(), &io, &count, TRUE);
  }

  std::unique_ptr<LocalPipe> LocalPipe::create(const std::wstring &name, const std::wstring &user, HANDLE closing, bool several) {
    // Only this user and Windows itself. Without all rights the user can't add a pipe of their own under this name. The
    // label lets a program with normal rights connect, but none with fewer, such as a page in a browser.
    const auto rules = (system_rights() ? L"O:SYD:P(A;;" + std::to_wstring(caller) : std::wstring(L"D:P(A;;GA")) + L";;;" + user +
                       L")(A;;GA;;;SY)S:(ML;;NWNR;;;ME)";
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, FALSE};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(rules.c_str(), SDDL_REVISION_1, &security.lpSecurityDescriptor, nullptr))
      throw std::runtime_error("Cannot create a local pipe");
    const auto raw = CreateNamedPipeW(pipe_name(name).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (several ? 0 : FILE_FLAG_FIRST_PIPE_INSTANCE),
                                      PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                      several ? PIPE_UNLIMITED_INSTANCES : 1, 1 << 16, 1 << 16, 0, &security);
    LocalFree(security.lpSecurityDescriptor);
    if (raw == INVALID_HANDLE_VALUE) return nullptr;
    auto pipe = std::unique_ptr<LocalPipe>(new LocalPipe(raw, closing));
    // Someone else who had this name first would also decide who gets in.
    return !system_rights() || pipe->trusted() ? std::move(pipe) : nullptr;
  }

  bool LocalPipe::accept(DWORD timeout) {
    DWORD count = 0;
    if (finish(count, timeout, [&](OVERLAPPED *io) { return ConnectNamedPipe(pipe.get(), io); })) return true;
    DisconnectNamedPipe(pipe.get());
    return false;
  }

  void LocalPipe::release() {
    FlushFileBuffers(pipe.get());
    DisconnectNamedPipe(pipe.get());
  }

  std::unique_ptr<LocalPipe> LocalPipe::connect(const std::wstring &name) {
    const auto raw = CreateFileW(pipe_name(name).c_str(), caller, 0, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    return raw == INVALID_HANDLE_VALUE ? nullptr : std::unique_ptr<LocalPipe>(new LocalPipe(raw, nullptr));
  }

  bool LocalPipe::read(std::string &bytes, DWORD timeout) {
    char buffer[16384];
    DWORD count = 0;
    if (!finish(count, timeout, [&](OVERLAPPED *io) { return ReadFile(pipe.get(), buffer, sizeof(buffer), nullptr, io); }) || !count)
      return false;
    bytes.append(buffer, count);
    return true;
  }

  bool LocalPipe::write(std::string_view bytes, DWORD timeout) {
    std::lock_guard lock(writing);
    while (!bytes.empty()) {
      DWORD count = 0;
      const auto size = DWORD(std::min<size_t>(bytes.size(), 1 << 18));
      if (!finish(count, timeout, [&](OVERLAPPED *io) { return WriteFile(pipe.get(), bytes.data(), size, nullptr, io); }) || !count)
        return false;
      bytes.remove_prefix(count);
    }
    return true;
  }

  bool LocalPipe::trusted() const {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(pipe.get(), SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &descriptor)) return false;
    const bool result = owner && IsWellKnownSid(owner, WinLocalSystemSid);
    LocalFree(descriptor);
    return result;
  }
}
