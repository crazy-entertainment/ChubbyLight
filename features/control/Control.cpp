// The feature "Shared control": while someone watches this PC, the user here sees who it is. The watched screens get a frame in that
// person's color, and while they move the mouse, so does the pointer, with their name beside it. Whoever watches sees none of it.
// The service starts this program with the user's rights and says who watches, see service/channels.h. It ends with its input.
#include "Text.h"
#include "../../client/ActivityWindow.h"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <dwmapi.h>
#include <objidl.h>
#include <shellapi.h>
#include <algorithm>
namespace Gdiplus { using std::max, std::min; }  // Its headers expect the ones from Windows, which get in the way everywhere else.
#include <gdiplus.h>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using nlohmann::json;

namespace {
    // Far apart, and readable on light and dark.
    constexpr COLORREF colors[] = {RGB(255, 93, 143), RGB(61, 178, 255), RGB(61, 220, 151), RGB(255, 176, 46),
                                   RGB(179, 136, 255), RGB(255, 107, 74), RGB(46, 217, 217), RGB(232, 227, 55)};
    constexpr UINT news = WM_APP;
    constexpr wchar_t type[] = L"ChubbyLight.Mark";

    struct Person {
        std::wstring name;
        COLORREF color;
        bool operator==(const Person &) const = default;
    };
    std::vector<Person> people;
    size_t control = 0;
    std::vector<std::wstring> screens;
    std::vector<HWND> frames;
    HWND mark, listener, typing;
    int writer = -1;
    ULONGLONG fading = 0;
    bool moving = false;  // Someone who watches moves the mouse. The service knows it from Sunshine.
    bool mine = false;    // The last movement came from a mouse of this PC.

    std::wstring name(const std::string &text) {
        auto result = wide(text);
        std::ranges::replace_if(result, [](wchar_t c) { return c < 32; }, L' ');
        return result;
    }

    // Before the version of May 2020 whoever watches would see black windows instead of none.
    bool can_hide() {
        RTL_OSVERSIONINFOW version{sizeof(version)};
        const auto ask = reinterpret_cast<LONG(WINAPI *)(RTL_OSVERSIONINFOW *)>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
        return ask && !ask(&version) && version.dwBuildNumber >= 19041;
    }

    // On top, but the mouse goes through it, and it is missing in every picture that is taken of the screen.
    HWND window() {
        const HWND made = chubby::activityWindow(type);
        if (!made) ExitProcess(1);
        return made;
    }

    // Games and films in fullscreen are left alone. Something on top of them would cost pictures per second.
    bool undisturbed() {
        QUERY_USER_NOTIFICATION_STATE state{};
        return SUCCEEDED(SHQueryUserNotificationState(&state)) && (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_BUSY);
    }

    bool watched(HMONITOR monitor) {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        return GetMonitorInfoW(monitor, &info) && std::ranges::find(screens, std::wstring(info.szDevice)) != screens.end();
    }

    void frame() {
        for (const auto handle : frames) DestroyWindow(handle);
        frames.clear();
        if (people.empty() || undisturbed()) return;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM) -> BOOL {
            MONITORINFO info{sizeof(info)};
            if (!watched(monitor) || !GetMonitorInfoW(monitor, &info)) return TRUE;
            const auto [left, top, right, bottom] = info.rcMonitor;
            const int thick = std::max(3L, (right - left) / 640);
            // Four strips. Windows would take one window of this size for a program in fullscreen and hold back all notifications.
            for (const RECT edge : {RECT{left, top, right, top + thick}, RECT{left, bottom - thick, right, bottom},
                                    RECT{left, top + thick, left + thick, bottom - thick}, RECT{right - thick, top + thick, right, bottom - thick}}) {
                const HWND handle = window();
                if (!handle) continue;
                SetLayeredWindowAttributes(handle, 0, 255, LWA_ALPHA);
                SetWindowPos(handle, HWND_TOPMOST, edge.left, edge.top, edge.right - edge.left, edge.bottom - edge.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                frames.push_back(handle);
            }
            return TRUE;
        }, 0);
    }

    // The pointer as Windows shows it, as a shape: every pixel it covers.
    struct Shape {
        int width = 0, height = 0, x = 0, y = 0;  // The last two are the point it points with.
        std::vector<bool> covered;
    };
    Shape shape(HCURSOR cursor, UINT dpi) {
        ICONINFO icon{};
        if (!GetIconInfo(cursor, &icon)) return {};
        BITMAP bitmap{};
        GetObjectW(icon.hbmMask, sizeof(bitmap), &bitmap);
        const int own = bitmap.bmWidth ? bitmap.bmWidth : 32;
        // Windows enlarges the pointer with the scale of the screen and the size chosen in its settings.
        DWORD chosen = 32, bytes = sizeof(chosen);
        RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"CursorBaseSize", RRF_RT_REG_DWORD, nullptr, &chosen, &bytes);
        const int size = std::max(own, MulDiv(GetSystemMetricsForDpi(SM_CXCURSOR, dpi), std::clamp<int>(chosen, 32, 256), 32));
        Shape result{size, size, int(icon.xHotspot) * size / own, int(icon.yHotspot) * size / own, std::vector<bool>(size_t(size) * size)};
        DeleteObject(icon.hbmMask);
        if (icon.hbmColor) DeleteObject(icon.hbmColor);
        // Drawn on black and on white. What comes out the same both times, or reversed, belongs to the pointer.
        BITMAPINFO info{{sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB}};
        const HDC canvas = CreateCompatibleDC(nullptr);
        std::vector<DWORD> looks[2];
        for (const bool white : {false, true}) {
            DWORD *pixels;
            const HBITMAP picture = CreateDIBSection(canvas, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
            if (!picture) break;
            const auto before = SelectObject(canvas, picture);
            std::fill_n(pixels, size_t(size) * size, white ? 0xFFFFFFu : 0u);
            DrawIconEx(canvas, 0, 0, cursor, size, size, 0, nullptr, DI_NORMAL);
            GdiFlush();
            looks[white].assign(pixels, pixels + size_t(size) * size);
            SelectObject(canvas, before);
            DeleteObject(picture);
        }
        DeleteDC(canvas);
        if (looks[0].empty() || looks[1].empty()) return {};
        for (size_t i = 0; i < result.covered.size(); ++i) {
            const int black = GetGValue(looks[0][i]), white = GetGValue(looks[1][i]);
            result.covered[i] = white - black < 128;
        }
        return result;
    }

    // Paints the outline and the name, and says where the pointer's point lies in the picture.
    POINT paint(HWND handle, HCURSOR cursor, const Person &person, UINT dpi, BYTE opacity = 255) {
        const auto pointer = cursor ? shape(cursor, dpi) : Shape{};
        const float scale = float(dpi) / 96;
        const int edge = int(std::ceil(3 * scale));
        Gdiplus::Bitmap measure(1, 1, PixelFormat32bppPARGB);
        Gdiplus::Graphics ruler(&measure);
        const Gdiplus::FontFamily family(L"Segoe UI");
        const Gdiplus::Font font(&family, 12 * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        const auto name = cursor ? L"Mouse · " + person.name.substr(0, 32) : person.name.substr(0, 32) + L" is typing";
        Gdiplus::RectF text;
        ruler.MeasureString(name.c_str(), INT(name.size()), &font, Gdiplus::PointF(0, 0), &text);
        // Below and to the right of what the pointer really covers. Its picture is often larger.
        int right = pointer.x, bottom = pointer.y;
        for (int y = 0; y < pointer.height; ++y) for (int x = 0; x < pointer.width; ++x)
            if (pointer.covered[size_t(y) * pointer.width + x]) right = std::max(right, x), bottom = std::max(bottom, y);
        const float left = edge + right * 0.8f, top = edge + bottom + 2 * scale, high = text.Height + 2 * scale, wide = text.Width + 8 * scale;
        const int width = int(std::max(left + wide, float(pointer.width))) + 2 * edge, height = int(top + high) + 2 * edge;
        BITMAPINFO info{{sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB}};
        const HDC canvas = CreateCompatibleDC(nullptr);
        DWORD *pixels;
        const HBITMAP picture = CreateDIBSection(canvas, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
        const POINT point{edge + pointer.x, edge + pointer.y};
        if (!picture) return DeleteDC(canvas), point;
        const auto before = SelectObject(canvas, picture);
        std::fill_n(pixels, size_t(width) * height, 0u);
        const auto color = [&](float strength) {
            const auto part = [&](BYTE value) { return DWORD(value * strength + 0.5f); };
            return DWORD(255 * strength + 0.5f) << 24 | part(GetRValue(person.color)) << 16 | part(GetGValue(person.color)) << 8 | part(GetBValue(person.color));
        };
        for (int y = 0; y < pointer.height; ++y) for (int x = 0; x < pointer.width; ++x) {
            if (!pointer.covered[size_t(y) * pointer.width + x]) continue;
            for (int b = -edge; b <= edge; ++b) for (int a = -edge; a <= edge; ++a) {
                const float strength = std::clamp(edge + 0.5f - std::hypot(float(a), float(b)), 0.0f, 1.0f);
                auto &pixel = pixels[size_t(edge + y + b) * width + edge + x + a];
                if (const auto wanted = color(strength); wanted >> 24 > pixel >> 24) pixel = wanted;
            }
        }
        {
            Gdiplus::Bitmap target(width, height, width * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE *>(pixels));
            Gdiplus::Graphics brush(&target);
            brush.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            brush.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
            const float round = std::min(high, 10 * scale);
            Gdiplus::GraphicsPath label;
            label.AddArc(left, top, round, round, 180, 90);
            label.AddArc(left + wide - round, top, round, round, 270, 90);
            label.AddArc(left + wide - round, top + high - round, round, round, 0, 90);
            label.AddArc(left, top + high - round, round, round, 90, 90);
            label.CloseFigure();
            const Gdiplus::SolidBrush back(Gdiplus::Color(255, GetRValue(person.color), GetGValue(person.color), GetBValue(person.color)));
            const Gdiplus::SolidBrush ink(Gdiplus::Color(255, 20, 18, 28));
            brush.FillPath(&back, &label);
            brush.DrawString(name.c_str(), INT(name.size()), &font, Gdiplus::PointF(left + 4 * scale, top + scale), &ink);
        }
        const SIZE size{width, height};
        POINT origin{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
        UpdateLayeredWindow(handle, nullptr, nullptr, const_cast<SIZE *>(&size), canvas, &origin, 0, &blend, ULW_ALPHA);
        SelectObject(canvas, before);
        DeleteObject(picture);
        DeleteDC(canvas);
        return point;
    }

    // Keeps the mark at the pointer. False once there is nothing to show any more.
    bool follow() {
        static HCURSOR painted = nullptr;
        static Person painted_for;
        static UINT painted_at = 0;
        static POINT point{}, last{};
        CURSORINFO now{sizeof(now)};
        // A game hides the pointer, and then there is nothing to mark. Nobody sits in front of a virtual screen.
        const bool shown = moving && !mine && !people.empty() && GetCursorInfo(&now) && now.flags == CURSOR_SHOWING && !undisturbed() &&
                           watched(MonitorFromPoint(now.ptScreenPos, MONITOR_DEFAULTTONEAREST));
        if (!shown) {
            ShowWindow(mark, SW_HIDE);
            return false;
        }
        UINT dpi = 96;
        if (const HWND below = WindowFromPoint(now.ptScreenPos)) dpi = GetDpiForWindow(below) ? GetDpiForWindow(below) : dpi;
        if (now.hCursor != painted || people[control] != painted_for || dpi != painted_at) {
            point = paint(mark, now.hCursor, people[control], dpi);
            painted = now.hCursor;
            painted_for = people[control];
            painted_at = dpi;
            last = {LONG_MIN, 0};
        }
        if (now.ptScreenPos.x != last.x || now.ptScreenPos.y != last.y || !IsWindowVisible(mark))
            SetWindowPos(mark, HWND_TOPMOST, now.ptScreenPos.x - point.x, now.ptScreenPos.y - point.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        last = now.ptScreenPos;
        return true;
    }

    // A keyboard need not belong to the person currently moving the mouse.
    void show_typing() {
        static Person last;
        const auto elapsed = GetTickCount64() - fading;
        if (writer >= 0 && size_t(writer) < people.size()) last = people[writer];
        else if (!fading || elapsed >= 260) {
            fading = 0;
            KillTimer(listener, 2);
            ShowWindow(typing, SW_HIDE);
            return;
        }
        // The keyboard is shared across displays. Keep its label on the host's main screen
        // even if the pointer is parked on an unshared monitor.
        RECT work{};
        if (screens.empty() || undisturbed() || !SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
            ShowWindow(typing, SW_HIDE);
            return;
        }
        paint(typing, nullptr, last, GetDpiForWindow(typing), fading ? BYTE(255 - elapsed * 255 / 260) : 255);
        RECT size{};
        GetWindowRect(typing, &size);
        SetWindowPos(typing, HWND_TOPMOST, work.right - (size.right - size.left) - 22,
                     work.bottom - (size.bottom - size.top) - 22, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    LRESULT CALLBACK procedure(HWND handle, UINT message, WPARAM a, LPARAM b) {
        if (message == WM_INPUT) {
            RAWINPUTHEADER from{};
            UINT size = sizeof(from);
            // Windows names no device for a movement that a program sent. That is how Sunshine moves the mouse.
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(b), RID_HEADER, &from, &size, sizeof(from)) != UINT(-1) && from.hDevice) {
                // Only inspect the device header, never the keys. Send at most one activity hint per 200 ms.
                const bool keys = from.dwType == RIM_TYPEKEYBOARD;
                static ULONGLONG last[2]{};
                if (keys) { writer = -1; fading = 0; show_typing(); }
                else mine = true;
                if (GetTickCount64() - last[keys] >= 200) {
                    last[keys] = GetTickCount64();
                    std::cout << (keys ? "keyboard" : "mouse") << std::endl;
                }
            }
        } else if (message == WM_TIMER && handle == listener && a == 2) {
            show_typing();
        } else if (message == news) {
            const std::unique_ptr<json> now(reinterpret_cast<json *>(b));
            const auto before = std::exchange(screens, {});
            const bool some = !people.empty();
            people.clear();
            for (const auto &one : now->at("watching")) people.push_back({name(one.at("name").get<std::string>()), colors[one.at("number").get<size_t>() % std::size(colors)]});
            for (const auto &one : now->at("screens")) screens.push_back(name(one.get<std::string>()));
            control = std::min(now->at("control").get<size_t>(), people.empty() ? 0 : people.size() - 1);
            if (!moving && now->at("moving").get<bool>()) mine = false;
            moving = now->at("moving").get<bool>();
            const int next = now->value("typing", -1);
            if (next >= 0) { fading = 0; KillTimer(listener, 2); }
            else if (writer >= 0) { fading = GetTickCount64(); SetTimer(listener, 2, 16, nullptr); }
            writer = next;
            show_typing();
            if (screens != before || some == people.empty()) frame();
            else for (const auto one : frames) InvalidateRect(one, nullptr, TRUE);
        } else if (message == WM_ERASEBKGND) {
            RECT all;
            GetClientRect(handle, &all);
            SetDCBrushColor(reinterpret_cast<HDC>(a), people.empty() ? 0 : people[control].color);
            FillRect(reinterpret_cast<HDC>(a), &all, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            return 1;
        } else if ((message == WM_DISPLAYCHANGE || message == WM_TIMER) && handle == listener) {
            // Now and then something else gets on top, a screen changes, or a game begins or ends.
            static bool quiet = false;
            const bool before = std::exchange(quiet, undisturbed());
            if (message == WM_DISPLAYCHANGE || before != quiet) frame();
            else for (const auto one : frames) SetWindowPos(one, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        return DefWindowProcW(handle, message, a, b);
    }
}

int wmain() {
    if (!can_hide()) return 1;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ULONG_PTR token;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;
    WNDCLASSW kind{};
    kind.lpfnWndProc = procedure;
    kind.lpszClassName = type;
    RegisterClassW(&kind);
    // Hidden, but not a message window, because those don't hear about screens.
    listener = CreateWindowExW(WS_EX_TOOLWINDOW, type, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    mark = window();
    typing = window();
    // It only listens. Unlike a hook, this never holds up the mouse.
    const RAWINPUTDEVICE devices[] = {{1, 2, RIDEV_INPUTSINK, listener}, {1, 6, RIDEV_INPUTSINK, listener}};
    if (!listener || !mark || !typing || !RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE))) return 1;
    SetTimer(listener, 1, 1000, nullptr);
    std::thread([] {
        for (std::string line; std::getline(std::cin, line);) try { PostMessageW(listener, news, 0, reinterpret_cast<LPARAM>(new json(json::parse(line)))); }
            catch (const std::exception &) { break; }
        ExitProcess(0);
    }).detach();
    for (MSG message;;) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        // With every picture of the screen while there is something to follow. Otherwise the next message is soon enough.
        if (!follow() || FAILED(DwmFlush())) MsgWaitForMultipleObjects(0, nullptr, FALSE, moving ? 50 : INFINITE, QS_ALLINPUT);
    }
}
