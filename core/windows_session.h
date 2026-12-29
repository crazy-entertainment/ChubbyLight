#pragma once

#include <windows.h>
#include <cwchar>

namespace chubby {
  // True for the worker of the installed Windows service.
  inline bool system_rights() {
    static const bool result = [] {
      unsigned char sid[SECURITY_MAX_SID_SIZE];
      DWORD size = sizeof(sid);
      BOOL member = FALSE;
      return CreateWellKnownSid(WinLocalSystemSid, nullptr, sid, &size) && CheckTokenMembership(nullptr, sid, &member) && member;
    }();
    return result;
  }

  // With system rights, capture follows Windows to the lock screen and UAC, as in Sunshine.
  // Otherwise it belongs to the signed-in user's desktop and never follows a switch.
  inline bool desktop_reachable() {
    auto desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop) return false;
    wchar_t name[64]{};
    DWORD length = 0;
    const bool accessible = system_rights() || (GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &length) &&
                                                !_wcsicmp(name, L"Default"));
    CloseDesktop(desktop);
    return accessible;
  }
}
