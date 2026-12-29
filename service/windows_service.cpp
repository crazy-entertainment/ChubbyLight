#include "windows_service.h"
#include "household.h"
#include "inherited_handles.h"
#include "windows_session.h"
#include <sddl.h>
#include <shlobj.h>
#include <wtsapi32.h>
#include <atomic>
#include <fstream>
#include <thread>

namespace chubby {
  namespace fs = std::filesystem;
  namespace {
    // The launcher that is connected or was last.
    std::atomic<DWORD> launcher_session = 0xFFFFFFFF;
    std::wstring launcher_user;

    struct CloseServiceLater {
      void operator()(SC_HANDLE h) const { CloseServiceHandle(h); }
    };
    using ServiceHandle = std::unique_ptr<SC_HANDLE__, CloseServiceLater>;

    ServiceHandle open_service(const std::wstring &name, DWORD access) {
      ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
      return ServiceHandle(manager ? OpenServiceW(manager.get(), name.c_str(), access) : nullptr);
    }

    struct Configuration {
      alignas(QUERY_SERVICE_CONFIGW) unsigned char data[8192];
      const QUERY_SERVICE_CONFIGW *read(SC_HANDLE service) {
        DWORD size = 0;
        const auto result = reinterpret_cast<QUERY_SERVICE_CONFIGW *>(data);
        return service && QueryServiceConfigW(service, result, sizeof(data), &size) ? result : nullptr;
      }
    };

    // The service that runs exactly this program.
    ServiceHandle installed_service(const fs::path &program, const std::wstring &name) {
      auto service = open_service(name, SERVICE_QUERY_CONFIG | SERVICE_START);
      Configuration configuration;
      const auto found = configuration.read(service.get());
      if (!found) return nullptr;
      const std::wstring command = found->lpBinaryPathName;
      const auto expected = L"\"" + program.wstring() + L"\" service ";
      return command.size() >= expected.size() && !_wcsnicmp(command.c_str(), expected.c_str(), expected.size()) ? std::move(service) : nullptr;
    }
  }

  std::wstring control_pipe(const std::wstring &name) { return L"Control." + name; }

  void set_launcher(ULONG session, const std::wstring &user) {
    launcher_session = session;
    launcher_user = user;
  }

  LocalHandle user_token() {
    HANDLE raw = nullptr;
    DWORD session = 0;
    if (!system_rights() || !ProcessIdToSessionId(GetCurrentProcessId(), &session) || !WTSQueryUserToken(session, &raw)) return nullptr;
    return LocalHandle(raw);
  }

  LocalHandle launcher_token() {
    HANDLE raw = nullptr;
    if (!system_rights() || !WTSQueryUserToken(launcher_session, &raw)) return nullptr;
    LocalHandle token(raw);
    return user_id(raw) == launcher_user ? std::move(token) : nullptr;
  }

  LocalHandle own_token() {
    HANDLE raw = nullptr;
    require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw));
    return LocalHandle(raw);
  }

  std::wstring user_id(HANDLE token) {
    alignas(TOKEN_USER) unsigned char data[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(data);
    LPWSTR sid = nullptr;
    require(GetTokenInformation(token, TokenUser, data, size, &size) &&
            ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(data)->User.Sid, &sid));
    std::wstring result(sid);
    LocalFree(sid);
    return result;
  }

  void set_owner(const fs::path &device, const std::wstring &user) {
    std::wofstream file(device / L"owner");
    require(bool(file << user << std::flush));
  }

  std::wstring owner(const fs::path &device) {
    std::wstring user;
    std::wifstream(device / L"owner") >> user;
    require(!user.empty());
    return user;
  }

  bool theirs(const fs::path &device) try {
    const auto user = user_token();
    return !user || user_id(user.get()) == owner(device);
  } catch (const std::exception &) { return false; }

  bool starts_with_windows(const std::wstring &name) {
    const auto service = open_service(name, SERVICE_QUERY_CONFIG);
    Configuration configuration;
    const auto found = configuration.read(service.get());
    return found && found->dwStartType == SERVICE_AUTO_START;
  }

  void start_with_windows(const std::wstring &name, bool enabled) {
    if (enabled == starts_with_windows(name)) return;
    const auto service = open_service(name, SERVICE_CHANGE_CONFIG);
    require(service && ChangeServiceConfigW(service.get(), SERVICE_NO_CHANGE, enabled ? SERVICE_AUTO_START : SERVICE_DEMAND_START, SERVICE_NO_CHANGE,
                                            nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr));
  }

  AsUser::AsUser(LocalHandle user) : token(std::move(user)) {
    // The service without a user has nobody to be. Outside the service this already is the user.
    require(token ? ImpersonateLoggedOnUser(token.get()) != FALSE : !system_rights());
  }

  AsUser::~AsUser() {
    if (token && !RevertToSelf()) std::terminate();
  }

  fs::path user_folder(const std::wstring &name) {
    PWSTR path = nullptr;
    const auto token = user_token();
    require(token && !name.empty() && name.find_first_of(L"\\/:.") == name.npos &&
            SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, token.get(), &path)));
    const auto result = fs::path(path) / name;
    CoTaskMemFree(path);
    return result;
  }

  static bool in_program_files(const fs::path &program) {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &path))) return false;
    const auto folder = std::wstring(path) + L"\\";
    CoTaskMemFree(path);
    return !_wcsnicmp(program.c_str(), folder.c_str(), folder.size());
  }

  void relay(const fs::path &program, const fs::path &device) {
    const auto name = device.lexically_normal().parent_path().filename().wstring();
    const auto service = installed_service(program, name);
    if (!service && !in_program_files(program)) return;
    std::unique_ptr<LocalPipe> pipe;
    // After a quick restart the previous worker may still be closing its streams.
    const auto start = GetTickCount64();
    for (bool wait = !!service; wait && !pipe && GetTickCount64() - start < 25000;) {
      wait = StartServiceW(service.get(), 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
      for (int i = 0; wait && i < 20 && !pipe; ++i) {
        Sleep(50);
        pipe = LocalPipe::connect(control_pipe(name));
        // It belongs to another Windows user, or a launcher is already there.
        if (!pipe) wait = GetLastError() != ERROR_ACCESS_DENIED && (GetLastError() != ERROR_PIPE_BUSY || GetTickCount64() - start < 3000);
      }
    }
    // Another program could have claimed the name first.
    if (!pipe || !pipe->trusted()) ExitProcess(service_unavailable);

    const auto input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    std::thread([pipe=pipe.get(), input] {
      char buffer[16384];
      DWORD count = 0;
      while (ReadFile(input, buffer, sizeof(buffer), &count, nullptr) && count)
        if (!pipe->write({buffer, count})) return;
      // The launcher is gone. What it asked for before still gets its answer.
      pipe->write("{\"op\":\"gone\"}\n");
    }).detach();
    std::string bytes;
    while (pipe->read(bytes)) {
      for (std::string_view rest = bytes; !rest.empty();) {
        DWORD count = 0;
        if (!WriteFile(output, rest.data(), DWORD(rest.size()), &count, nullptr) || !count) break;
        rest.remove_prefix(count);
      }
      bytes.clear();
    }
    // The input thread may still wait for the launcher. End the process without it.
    ExitProcess(0);
  }

  // From here on, the part that Windows starts. It follows Sunshine's sunshinesvc.cpp.
  namespace {
    std::vector<std::wstring> service_arguments;
    fs::path service_program;
    SERVICE_STATUS_HANDLE service_handle;
    SERVICE_STATUS service_status{SERVICE_WIN32_OWN_PROCESS, SERVICE_START_PENDING};
    HANDLE stop_event, session_event;

    void report(DWORD state, DWORD error = NO_ERROR) {
      service_status.dwCurrentState = state;
      service_status.dwWin32ExitCode = error;
      service_status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PRESHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE : 0;
      service_status.dwWaitHint = state == SERVICE_RUNNING || state == SERVICE_STOPPED ? 0 : 25000;
      SetServiceStatus(service_handle, &service_status);
    }

    DWORD WINAPI service_control(DWORD code, DWORD, void *, void *) {
      switch (code) {
        case SERVICE_CONTROL_INTERROGATE: return NO_ERROR;
        case SERVICE_CONTROL_SESSIONCHANGE: SetEvent(session_event); return NO_ERROR;
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_PRESHUTDOWN:
          report(SERVICE_STOP_PENDING);
          SetEvent(stop_event);
          return NO_ERROR;
      }
      return ERROR_CALL_NOT_IMPLEMENTED;
    }

    // Our own system token, moved to the session of the user at the PC.
    LocalHandle session_token(DWORD session) {
      HANDLE raw = nullptr;
      require(OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE, &raw));
      LocalHandle own(raw);
      require(DuplicateTokenEx(own.get(), TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &raw));
      LocalHandle token(raw);
      require(SetTokenInformation(raw, TokenSessionId, &session, sizeof(session)));
      return token;
    }

    // Until it ends by itself, Windows stops the service, or another session comes to the PC's screen.
    DWORD run_worker(DWORD session) {
      const auto token = session_token(session);
      // The worker reads nothing from this pipe. It ends when the pipe closes, even if this process crashes.
      SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
      HANDLE read = nullptr, write = nullptr;
      require(CreatePipe(&read, &write, &inherit, 0));
      LocalHandle reader(read), writer(write);
      require(SetHandleInformation(write, HANDLE_FLAG_INHERIT, 0));

      auto command = L"\"" + service_program.wstring() + L"\" serve";
      for (const auto &value : service_arguments) command += L" " + value;
      InheritedHandles attributes({&read, 1});
      STARTUPINFOEXW start{};
      wchar_t desktop[] = L"winsta0\\default";
      start.StartupInfo.cb = sizeof(start);
      start.StartupInfo.lpDesktop = desktop;
      start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
      start.StartupInfo.hStdInput = read;
      start.lpAttributeList = attributes.get();
      PROCESS_INFORMATION child{};
      const bool started = CreateProcessAsUserW(token.get(), service_program.c_str(), command.data(), nullptr, nullptr, TRUE,
                                                CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                                service_program.parent_path().c_str(), &start.StartupInfo, &child);
      require(started);
      LocalHandle process(child.hProcess), thread(child.hThread);
      reader.reset();

      const HANDLE waits[] = {child.hProcess, stop_event, session_event};
      for (;;) {
        const auto signal = WaitForMultipleObjects(DWORD(std::size(waits)), waits, FALSE, INFINITE);
        DWORD code = 1;
        if (signal == WAIT_OBJECT_0) return GetExitCodeProcess(child.hProcess, &code) ? code : 1;
        // Locking and signing in to another session both arrive here. Only a different session ends this worker.
        if (signal == WAIT_OBJECT_0 + 2 && WTSGetActiveConsoleSessionId() == session) continue;
        break;
      }
      writer.reset();
      if (WaitForSingleObject(child.hProcess, 20000) != WAIT_OBJECT_0) TerminateProcess(child.hProcess, 1);
      return 1;
    }

    // Like Sunshine's service: whatever session is at the PC's screen gets a worker, also the one that waits for a sign-in.
    // Without "Start with Windows" the service ends with its first worker, as the launcher starts it when needed.
    void follow_screen() {
      for (;;) {
        DWORD code = 1;
        try {
          if (const auto session = WTSGetActiveConsoleSessionId(); session != 0xFFFFFFFF) code = run_worker(session);
        } catch (const std::exception &) { /* Windows is still starting, or the session is just ending. */ }
        if (code == quit || !starts_with_windows(service_arguments.front())) return;
        if (WaitForSingleObject(stop_event, 3000) == WAIT_OBJECT_0) return;
      }
    }

    void WINAPI service_main(DWORD, LPWSTR *) {
      service_handle = RegisterServiceCtrlHandlerExW(L"", service_control, nullptr);
      if (!service_handle) return;
      stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
      session_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      DWORD error = NO_ERROR;
      try {
        require(stop_event && session_event && !service_arguments.empty());
        report(SERVICE_RUNNING);
        follow_screen();
      } catch (const std::exception &) {
        error = GetLastError();
        if (!error) error = ERROR_SERVICE_NEVER_STARTED;
      }
      report(SERVICE_STOPPED, error);
    }
  }

  int windows_service(const fs::path &program, std::vector<std::wstring> arguments) {
    service_program = program;
    service_arguments = std::move(arguments);
    wchar_t name[] = L"";
    const SERVICE_TABLE_ENTRYW table[] = {{name, service_main}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
  }

  LocalHandle service_closing() {
    LocalHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    require(event && GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE);
    std::thread([event=event.get(), input=GetStdHandle(STD_INPUT_HANDLE)] {
      char byte;
      DWORD count = 0;
      while (ReadFile(input, &byte, 1, &count, nullptr) && count) {}
      SetEvent(event);
    }).detach();
    return event;
  }
}
