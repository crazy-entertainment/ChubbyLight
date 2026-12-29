#pragma once
#include <windows.h>
#include <thread>

// Unpacking takes seconds, and more on a new PC, where Windows checks every file. Without a sign people click a second time. So a small
// window says that ChubbyLight is opening, until the program that was unpacked shows its own.
class Opening {
public:
    Opening() : window(std::thread([this] { show(); })) {}
    ~Opening() { close(); }

    // Returns once this program shows a window, or has ended.
    void until(HANDLE process) {
        const DWORD id = GetProcessId(process);
        while (WaitForSingleObject(process, 50) == WAIT_TIMEOUT && EnumWindows([](HWND other, LPARAM wanted) -> BOOL {
            DWORD owner = 0;
            GetWindowThreadProcessId(other, &owner);
            return owner != DWORD(wanted) || !IsWindowVisible(other);  // It stops at the first one.
        }, LPARAM(id))) {}
        close();
    }

private:
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread window;

    void close() {
        if (!window.joinable()) return;
        SetEvent(done);
        window.join();
        CloseHandle(done);
    }

    static LRESULT CALLBACK draw(HWND self, UINT message, WPARAM word, LPARAM value) {
        if (message != WM_PAINT) return DefWindowProcW(self, message, word, value);
        PAINTSTRUCT paint;
        const HDC to = BeginPaint(self, &paint);
        RECT area;
        GetClientRect(self, &area);
        const int unit = area.bottom / 6;
        const auto icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, unit * 3, unit * 3, 0));
        DrawIconEx(to, unit * 2, unit * 3 / 2, icon, unit * 3, unit * 3, 0, nullptr, DI_NORMAL);
        if (icon) DestroyIcon(icon);
        const HFONT font = CreateFontW(-unit * 5 / 4, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        const auto before = SelectObject(to, font);
        SetBkMode(to, TRANSPARENT);
        SetTextColor(to, RGB(246, 245, 252));
        area.left = unit * 6;
        DrawTextW(to, L"Opening ChubbyLight…", -1, &area, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        SelectObject(to, before);
        DeleteObject(font);
        EndPaint(self, &paint);
        return 0;
    }

    void show() const {
        // Whoever doesn't have to wait doesn't see it.
        if (WaitForSingleObject(done, 400) == WAIT_OBJECT_0) return;
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const HBRUSH dark = CreateSolidBrush(RGB(27, 28, 35));
        WNDCLASSEXW look{sizeof(look)};
        look.lpfnWndProc = draw;
        look.hInstance = GetModuleHandleW(nullptr);
        look.hIcon = LoadIconW(look.hInstance, MAKEINTRESOURCEW(1));
        look.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32650));  // The arrow with a circle: something is starting.
        look.hbrBackground = dark;
        look.lpszClassName = L"ChubbyLight opening";
        RegisterClassExW(&look);
        const int unit = int(GetDpiForSystem()) / 6, width = unit * 22, height = unit * 6;
        const HWND self = CreateWindowExW(WS_EX_APPWINDOW, look.lpszClassName, L"ChubbyLight", WS_POPUP, (GetSystemMetrics(SM_CXSCREEN) - width) / 2,
                                          (GetSystemMetrics(SM_CYSCREEN) - height) / 2, width, height, nullptr, nullptr, look.hInstance, nullptr);
        if (self) SetWindowRgn(self, CreateRoundRectRgn(0, 0, width + 1, height + 1, unit, unit), FALSE);
        if (self) ShowWindow(self, SW_SHOW);
        while (MsgWaitForMultipleObjects(1, &done, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
            for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&message);
        if (self) DestroyWindow(self);
        UnregisterClassW(look.lpszClassName, look.hInstance);
        DeleteObject(dark);
    }
};
