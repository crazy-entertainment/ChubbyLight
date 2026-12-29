#pragma once
#include <windows.h>

namespace chubby {
// Some Windows drivers reject capture exclusion on an already layered window.
// Keep the label hidden until both settings are in effect.
inline HWND activityWindow(const wchar_t *type, HWND owner = nullptr)
{
    const DWORD style = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | (owner ? 0 : WS_EX_TOPMOST);
    const HWND window = CreateWindowExW(style, type, L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr, nullptr, nullptr);
    if (!window) return nullptr;
    DWORD affinity = 0;
    if (SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE) &&
        SetWindowLongPtrW(window, GWL_EXSTYLE, style | WS_EX_LAYERED) &&
        GetWindowDisplayAffinity(window, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE) return window;
    DestroyWindow(window);
    return nullptr;
}
}
