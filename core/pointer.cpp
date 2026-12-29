#include "pointer.h"
#include <cmath>
#include <cstdlib>
#include <cwchar>

namespace chubby {
  bool GamePointer::update(const Pointer &now) {
    if (!now.hidden || now.front != game) game = nullptr;
    // A program may also hold the pointer while a button is down, such as for a slider.
    if (game || !now.hidden || !now.front || now.pressed) return game;
    const auto width = [](const RECT &r) { return r.right - r.left; };
    const auto height = [](const RECT &r) { return r.bottom - r.top; };
    const bool locked = width(now.clip) < width(now.desktop) || height(now.clip) < height(now.desktop);
    // On a single screen, the area a fullscreen game locks can be the whole desktop. That looks the same as no lock.
    const auto &w = now.window, &m = now.monitor;
    const bool fullscreen = w.left <= m.left && w.top <= m.top && w.right >= m.right && w.bottom >= m.bottom;
    const bool middle = std::abs(now.at.x - (w.left + w.right) / 2) <= 2 && std::abs(now.at.y - (w.top + w.bottom) / 2) <= 2;
    if (locked || (fullscreen && (now.captured || middle))) game = now.front;
    return game;
  }

  bool pointer_captured() {
    static GamePointer pointer;
    CURSORINFO cursor{sizeof(cursor)};
    GUITHREADINFO input{sizeof(input)};
    MONITORINFO monitor{sizeof(monitor)};
    Pointer now;
    now.front = GetForegroundWindow();
    now.hidden = GetSystemMetrics(SM_MOUSEPRESENT) && GetCursorInfo(&cursor) && !(cursor.flags & (CURSOR_SHOWING | CURSOR_SUPPRESSED)) &&
                 GetClipCursor(&now.clip) && GetWindowRect(now.front, &now.window) &&
                 GetMonitorInfoW(MonitorFromWindow(now.front, MONITOR_DEFAULTTONEAREST), &monitor);
    for (int button : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) now.pressed |= GetAsyncKeyState(button) < 0;
    now.captured = GetGUIThreadInfo(0, &input) && input.hwndCapture == now.front;
    now.at = cursor.ptScreenPos;
    now.monitor = monitor.rcMonitor;
    now.desktop = {0, 0, GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    return pointer.update(now);
  }

  std::optional<std::pair<int, int>> pointer_on(const wchar_t *screen) {
    POINT at{};
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetCursorPos(&at) || !GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &monitor) || std::wcscmp(monitor.szDevice, screen)) return {};
    const auto &area = monitor.rcMonitor;
    if (area.right - area.left < 2 || area.bottom - area.top < 2 || !PtInRect(&area, at)) return {};
    return std::pair{MulDiv(at.x - area.left, 65535, area.right - area.left - 1), MulDiv(at.y - area.top, 65535, area.bottom - area.top - 1)};
  }

  std::optional<std::pair<int, int>> Movements::since(const void *viewer, float x, float y, float width, float height, bool game, Clock::time_point now) {
    // A picture of negative size marks a position that may lie beyond it, see client_to_touchport in Sunshine's input.cpp.
    const Last here = width < 0 ? Last{-x, -y, -width, -height} : Last{x, y, width, height};
    if (game && !held) taken = now;
    held = game;
    const auto [known, first] = last.try_emplace(viewer, here);
    auto &before = known->second;
    if (!game || now - taken > std::chrono::seconds(2)) {
      before = here;
      return {};
    }
    // In a picture of another size the same number is another place.
    if (first || before.width != here.width || before.height != here.height) before = here;
    const std::pair moved{int(std::lround(here.x - before.x)), int(std::lround(here.y - before.y))};
    before.x += moved.first;
    before.y += moved.second;
    return moved;
  }
}
