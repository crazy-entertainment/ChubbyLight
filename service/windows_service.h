#pragma once
#include "local_pipe.h"
#include <filesystem>
#include <string>
#include <vector>

namespace chubby {
  // The launcher has the user's normal rights. The host needs the rights of Windows itself to show and control
  // administrator windows, UAC and the lock screen. As in Sunshine, a Windows service starts it in the session at the
  // PC's screen, also while nobody is signed in. The launcher talks to it through a local pipe, one line per message.
  // The folder of an installation, its service, its data and this pipe all have the same name.
  std::wstring control_pipe(const std::wstring &name);

  // Exit code of an installed copy that can't reach its service. It never carries on with fewer rights, because
  // administrator windows and the lock screen would stop working without a word.
  constexpr int service_unavailable = 3;
  // What the service's worker ends with if it shall not start again.
  constexpr int quit = 0;

  // Hands the launcher's pipes over to the installed service and ends this process with it. Only comes back if this copy
  // belongs to no service.
  void relay(const std::filesystem::path &program, const std::filesystem::path &device);

  // Entry point for Windows. The administrator who installed the service fixed the name and arguments.
  int windows_service(const std::filesystem::path &program, std::vector<std::wstring> arguments);

  // Below, everything concerns the service's worker in the user's session.

  // Signals when Windows wants the service to stop, or when it is gone.
  LocalHandle service_closing();
  // Whether the service starts with Windows, or only when the launcher asks for it.
  bool starts_with_windows(const std::wstring &name);
  void start_with_windows(const std::wstring &name, bool enabled);
  // Local data of the signed-in user, for a service with this name.
  std::filesystem::path user_folder(const std::wstring &name);
  // The user at the PC's screen with normal rights. Null outside the service and while nobody is signed in.
  LocalHandle user_token();
  // The user of the launcher that is connected or was last, in their own session. That can be one of Windows Remote Desktop.
  LocalHandle launcher_token();
  void set_launcher(ULONG session, const std::wstring &user);
  // Whoever runs this process.
  LocalHandle own_token();
  std::wstring user_id(HANDLE token);

  // Only the Windows user who set ChubbyLight up controls this PC, and it never shares the desktop of another.
  // The file beside the identity is written together with it.
  void set_owner(const std::filesystem::path &device, const std::wstring &user);
  std::wstring owner(const std::filesystem::path &device);
  // Whether nobody else is at the PC's screen.
  bool theirs(const std::filesystem::path &device);

  // Opens files as this user. The service must never open what lies in their folders with its own rights.
  class AsUser {
  public:
    explicit AsUser(LocalHandle user);
    ~AsUser();
    AsUser(const AsUser &) = delete;
    AsUser &operator=(const AsUser &) = delete;
  private:
    LocalHandle token;
  };
}
