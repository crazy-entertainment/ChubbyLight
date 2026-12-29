#include <winsock2.h>
#include "worker.h"
#include "windows_service.h"
#include "windows_session.h"
#include <iphlpapi.h>
#include <userenv.h>
#include "inherited_handles.h"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace chubby {
  namespace {
    void check(bool ok) {
      if (!ok) throw std::runtime_error("Cannot start or contact the streaming engine");
    }

    // A host or guest that ends by itself lets go of every key and button held for another PC. One that was killed can't, and a stuck
    // Ctrl then turns the next turn of the mouse wheel into a zoom.
    void release_input() {
      for (int key = 1; key < 255; ++key) {
        if (!(GetAsyncKeyState(key) & 0x8000)) continue;
        INPUT up{};
        constexpr std::pair<int, DWORD> buttons[] = {{VK_LBUTTON,MOUSEEVENTF_LEFTUP}, {VK_RBUTTON,MOUSEEVENTF_RIGHTUP}, {VK_MBUTTON,MOUSEEVENTF_MIDDLEUP},
                                                     {VK_XBUTTON1,MOUSEEVENTF_XUP}, {VK_XBUTTON2,MOUSEEVENTF_XUP}};
        if (const auto button = std::ranges::find(buttons, key, &std::pair<int, DWORD>::first); button != std::end(buttons)) {
          up.type = INPUT_MOUSE;
          up.mi.dwFlags = button->second;
          if (key == VK_XBUTTON1 || key == VK_XBUTTON2) up.mi.mouseData = key == VK_XBUTTON1 ? XBUTTON1 : XBUTTON2;
        } else {
          up.type = INPUT_KEYBOARD;
          up.ki.wVk = WORD(key);
          up.ki.dwFlags = KEYEVENTF_KEYUP;
        }
        SendInput(1, &up, sizeof(up));
      }
    }
  }

  Worker::Worker(const std::filesystem::path &program, const std::wstring &arguments, Role kind) : role(kind) {
    const auto dir = program.parent_path();
    auto args = L"\"" + program.wstring() + L"\" " + arguments;
    if (role == Role::viewer || ordinary()) {
      job.reset(CreateJobObjectW(nullptr, nullptr));
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
      limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      check(job && SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)));
    }

    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE read, write;
    check(CreatePipe(&read, &write, &security, 65536));
    LocalHandle reader(read);
    input.reset(write);
    check(SetHandleInformation(input.get(), HANDLE_FLAG_INHERIT, 0));
    auto sink = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr);
    check(sink != INVALID_HANDLE_VALUE);
    LocalHandle output(sink);
    HANDLE receiver, sender;
    check(CreatePipe(&receiver, &sender, &security, 65536));
    status.reset(receiver);
    LocalHandle report(sender);
    check(SetHandleInformation(receiver, HANDLE_FLAG_INHERIT, 0));
    HANDLE inherited[] = {read, sink, report.get()};
    InheritedHandles attributes(inherited);
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = read;
    start.StartupInfo.hStdOutput = role == Role::host ? sink : report.get();
    start.StartupInfo.hStdError = sink;
    start.lpAttributeList = attributes.get();
    PROCESS_INFORMATION child{};
    const auto flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT;
    const auto user = role == Role::viewer || role == Role::companion ? launcher_token() :
                      role == Role::guest || role == Role::display ? user_token() : nullptr;
    // They handle data from another PC. Never with the rights of Windows itself.
    check(!job || user || !system_rights());
    if (user) {
      void *environment = nullptr;
      check(CreateEnvironmentBlock(&environment, user.get(), FALSE));
      const bool started = CreateProcessAsUserW(user.get(), program.c_str(), args.data(), nullptr, nullptr, TRUE, flags | CREATE_UNICODE_ENVIRONMENT,
                                                environment, dir.c_str(), &start.StartupInfo, &child);
      DestroyEnvironmentBlock(environment);
      check(started);
    } else check(CreateProcessW(program.c_str(), args.data(), nullptr, nullptr, TRUE, flags, nullptr, dir.c_str(), &start.StartupInfo, &child));
    LocalHandle thread(child.hThread);
    process.reset(child.hProcess);
    pid = child.dwProcessId;
    if ((job && !AssignProcessToJobObject(job.get(), process.get())) || ResumeThread(thread.get()) == DWORD(-1)) {
      TerminateProcess(process.get(), 1);
      throw std::runtime_error("Cannot supervise the streaming engine");
    }
    DWORD mode = PIPE_NOWAIT;
    if (ordinary()) check(SetNamedPipeHandleState(input.get(), &mode, nullptr, nullptr));
    // Host stdout is reserved for upstream logging. Give it a dedicated status channel.
    if (role == Role::host) send({reinterpret_cast<const char *>(&sender), sizeof(sender)});
  }

  void Worker::end() {
    if (ordinary()) TerminateJobObject(job.get(), 1);
  }

  void Worker::stop() {
    {
      std::lock_guard lock(sending);
      if (!input) return;
      stopping = GetTickCount64();
      input.reset();
    }
    if (job && running()) {
      EnumWindows([](HWND window, LPARAM id) -> BOOL {
        DWORD owner;
        GetWindowThreadProcessId(window, &owner);
        // A service close is final even if closing the viewer by hand would keep the stream running.
        if (owner == static_cast<DWORD>(id) && IsWindowVisible(window)) PostMessageW(window, WM_CLOSE, 1, 0);
        return TRUE;
      }, pid);
    }
  }

  Worker::~Worker() {
    end();
    stop();
    // All screens start closing together. A stuck worker must not restart the grace period.
    auto wait = [&](DWORD timeout) {
      const auto elapsed = GetTickCount64() - stopping;
      return WaitForSingleObject(process.get(), elapsed < timeout ? timeout - DWORD(elapsed) : 0);
    };
    if (wait(2500) == WAIT_TIMEOUT && role != Role::feature) {
      // The next host needs its ports. A busy PC may take a while to end even a killed program.
      TerminateProcess(process.get(), 1);
      wait(12500);
    }
    DWORD code = 0;
    if ((role == Role::host || role == Role::guest) && GetExitCodeProcess(process.get(), &code) && code) release_input();
  }

  void Worker::send(std::string_view bytes) {
    DWORD count = 0;
    std::lock_guard lock(sending);
    check(bytes.size() <= 65536 && input && WriteFile(input.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr)
          && count == bytes.size());
  }

  bool Worker::running() const { return WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT; }

  DWORD Worker::exit_code() const {
    DWORD code;
    check(GetExitCodeProcess(process.get(), &code));
    return code;
  }

  std::string Worker::receive(bool wait) {
    DWORD count = 0;
    char buffer[4096];
    while (wait ? received.find('\n') == received.npos : PeekNamedPipe(status.get(), nullptr, 0, nullptr, &count, nullptr) && count) {
      if (!ReadFile(status.get(), buffer, wait ? DWORD(sizeof(buffer)) : (std::min)(count, DWORD(sizeof(buffer))), &count, nullptr) && wait) return {};
      check(count && received.size() < 65536);
      received.append(buffer, count);
    }
    const auto end = received.find('\n');
    if (end == received.npos) return {};
    auto line = received.substr(0, end);
    received.erase(0, end + 1);
    if (line.ends_with('\r')) line.pop_back();  // Windows programs end a line this way.
    return line;
  }

  std::string Worker::started_stream() {
    char id[64];
    DWORD count = 0;
    if (!PeekNamedPipe(status.get(), nullptr, 0, nullptr, &count, nullptr) || count < sizeof(id)) return {};
    check(ReadFile(status.get(), id, sizeof(id), &count, nullptr) && count == sizeof(id));
    return {id, sizeof(id)};
  }

  bool Worker::reported(char marker) const {
    // Each marker arrives at most once. Peeking leaves them in place for every reader.
    char markers[5];
    DWORD count = 0;
    return status && PeekNamedPipe(status.get(), markers, sizeof(markers), &count, nullptr, nullptr) &&
           std::string_view(markers, count).find(marker) != std::string_view::npos;
  }

  bool Worker::listening(unsigned short port) const {
    DWORD size = 0;
    GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
    if (!size) return false;
    std::vector<unsigned char> data(size);
    if (GetExtendedTcpTable(data.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR)
      return false;
    const auto table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID *>(data.data());
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
      const auto &entry = table->table[i];
      if (entry.dwOwningPid == pid && entry.dwLocalPort == htons(port)) return true;
    }
    return false;
  }
}
