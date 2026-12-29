// The feature "Multiple screens": several screens of one PC at the same time, each in its own window or together in one.
// Every screen has a viewer of its own, and each of these viewers loads this library. Setup adds it if the feature is ticked.
#include "../../client/Place.h"
#include <SDL_syswm.h>
#include <nlohmann/json.hpp>
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <vector>

#pragma comment(lib, "comctl32")

using Json = nlohmann::json;

namespace {
struct Picture {
    DWORD process;
    int width, height;
    RECT area;  // The screen's place on the desktop of the other PC. Empty until that PC says so.
};

constexpr wchar_t frameClass[] = L"ChubbyLight.Screens";
constexpr UINT layout = WM_APP + 51, fullscreen = WM_APP + 52;

std::vector<Picture> pictures;
std::mutex areas;
int own = -1;
bool together = false, maximize = false, enlarged = false, ending = false;
chubby::Tools tools;
HWND frame, tile;
HWND target;  // The last screen a drag was over. Beside all of them, it stays at the edge of that one.
WINDOWPLACEMENT normal{sizeof(normal)};

// Which picture a window shows, or -1.
int pictureOf(HWND window)
{
    DWORD id = 0;
    GetWindowThreadProcessId(window, &id);
    const auto found = std::ranges::find(pictures, id, &Picture::process);
    return !window || window == frame || found == pictures.end() ? -1 : int(found - pictures.begin());
}

bool inFront()
{
    const auto front = GetForegroundWindow();
    return together ? front && front == frame : pictureOf(front) >= 0;
}

void push(Uint32 type, SDL_WindowEventID window = SDL_WINDOWEVENT_NONE)
{
    SDL_Event event{};
    event.type = type;
    event.window.event = Uint8(window);
    SDL_PushEvent(&event);
}

HWND handleOf(SDL_Window *window)
{
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    return SDL_GetWindowWMInfo(window, &info) ? info.info.win.window : nullptr;
}

// One window for all screens. It belongs to the first viewer, and each viewer puts its own window into it.
void arrange()
{
    RECT area{};
    if (!GetClientRect(frame, &area) || !area.right || !area.bottom || IsIconic(frame)) return;
    const int count = int(pictures.size());
    const int columns = count == 2 && area.bottom > area.right ? 1 : count <= 4 ? 2 : 3;
    const int rows = (count + columns - 1) / columns;
    for (HWND child = GetWindow(frame, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        const int index = pictureOf(child);
        if (index < 0) continue;
        const int row = index / columns, col = index % columns;
        const int offset = (std::max)(0, (row + 1) * columns - count) * area.right / (2 * columns);
        const int x = area.right * col / columns, y = area.bottom * row / rows;
        SetWindowPos(child, nullptr, x + offset, y, area.right * (col + 1) / columns - x,
                     area.bottom * (row + 1) / rows - y, SWP_NOACTIVATE | SWP_NOZORDER | SWP_ASYNCWINDOWPOS);
    }
}

void toggleFullscreen()
{
    if (enlarged) {
        SetWindowLongPtrW(frame, GWL_STYLE, WS_CLIPCHILDREN | WS_VISIBLE | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(frame, &normal);
        SetWindowPos(frame, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    } else {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromWindow(frame, MONITOR_DEFAULTTONEAREST), &info) || !GetWindowPlacement(frame, &normal)) return;
        const auto &bounds = info.rcMonitor;
        SetWindowLongPtrW(frame, GWL_STYLE, WS_CLIPCHILDREN | WS_VISIBLE | WS_POPUP);
        SetWindowPos(frame, nullptr, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                     SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    enlarged = !enlarged;
}

LRESULT CALLBACK onFrame(HWND window, UINT message, WPARAM w, LPARAM l)
{
    switch (message) {
    case layout:
    case WM_SIZE:
        arrange();
        return 0;
    case fullscreen:
        toggleFullscreen();
        return 0;
    case WM_SETFOCUS:
        if (tile && GetParent(tile) == window) SetFocus(tile);
        return 0;
    case WM_CLOSE:
        push(SDL_QUIT);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

LRESULT CALLBACK onTile(HWND child, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR)
{
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        if (GetForegroundWindow() == frame) SetFocus(child);
        break;
    case WM_KILLFOCUS:
        // SDL may only notice the window around it. Held keys must not stay down when the keyboard moves to another screen.
        push(SDL_WINDOWEVENT, SDL_WINDOWEVENT_FOCUS_LOST);
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(child, onTile, id);
        // The window around them goes away with this program.
        for (HWND other = ending && !own ? GetWindow(frame, GW_CHILD) : nullptr; other; other = GetWindow(other, GW_HWNDNEXT))
            if (other != child && pictureOf(other) >= 0) PostMessageW(other, WM_CLOSE, 0, 0);
        break;
    }
    return DefSubclassProc(child, message, w, l);
}

bool createFrame(SDL_Window *window)
{
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = onFrame;
    wc.lpszClassName = frameClass;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance, L"IDI_ICON1");
    MONITORINFO display{sizeof(display)};
    wchar_t title[256]{};
    if (!RegisterClassW(&wc) || !GetMonitorInfoW(MonitorFromWindow(tile, MONITOR_DEFAULTTONEAREST), &display) ||
        !MultiByteToWideChar(CP_UTF8, 0, SDL_GetWindowTitle(window), -1, title, 256)) return false;
    const auto &area = display.rcWork;
    const int dx = (area.right - area.left) / 12, dy = (area.bottom - area.top) / 8;
    frame = CreateWindowExW(0, frameClass, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, area.left + dx, area.top + dy,
                            area.right - area.left - 2 * dx, area.bottom - area.top - 2 * dy, nullptr, nullptr, wc.hInstance, nullptr);
    return frame;
}

bool findFrame()
{
    for (const auto until = GetTickCount64() + 12000; GetTickCount64() < until; SDL_Delay(25))
        for (HWND other = nullptr; (other = FindWindowExW(nullptr, other, frameClass, nullptr));)
            if (pictureOf(other) == 0) {
                frame = other;
                return true;
            }
    return false;
}

bool join(SDL_Window *window)
{
    const bool create = !frame && !own;
    if (!tile || (!frame && !(create ? createFrame(window) : findFrame()))) return false;
    // Keep the original SDL window and decoder. Only its position belongs to the frame.
    SetWindowLongPtrW(tile, GWL_STYLE, WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
    SetParent(tile, frame);
    if (GetParent(tile) != frame || !SetWindowSubclass(tile, onTile, 1, 0)) return false;
    if (create) {
        if (maximize) toggleFullscreen();
        tools.conceal(frame);
        ShowWindow(frame, SW_SHOWNA);
    }
    PostMessageW(frame, layout, 0, 0);
    SDL_ShowWindow(window);
    if (create) SetFocus(tile);
    return true;
}

void CALLBACK onFront(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
{
    push(SDL_WINDOWEVENT, inFront() ? SDL_WINDOWEVENT_FOCUS_GAINED : SDL_WINDOWEVENT_FOCUS_LOST);
}

void show(SDL_Window *window)
{
    // The first viewer plays the sound for all. "Mute in the background" is about all of them too.
    // Locking the screen counts as well.
    if (!tile && !own)
        for (const DWORD change : {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_DESKTOPSWITCH})
            SetWinEventHook(change, change, nullptr, onFront, 0, 0, WINEVENT_OUTOFCONTEXT);
    tile = handleOf(window);
    if (!together) tools.base.show(window);
    else if (!join(window)) tools.fail();
}

bool focused(SDL_Window *window)
{
    return together ? inFront() && GetFocus() == tile : tools.base.focused(window);
}

bool pointer(SDL_Window *, int &x, int &y)
{
    POINT point{};
    if (!inFront() || !GetCursorPos(&point) || WindowFromPoint(point) != tile || !ScreenToClient(tile, &point)) return false;
    x = point.x;
    y = point.y;
    return true;
}

// How a picture of this size fits into a space, with bars where the shape differs.
struct Fit {
    double scale, x, y;
    Fit(double width, double height, double spaceWidth, double spaceHeight)
        : scale((std::min)(spaceWidth / width, spaceHeight / height)),
          x((spaceWidth - width * scale) / 2), y((spaceHeight - height * scale) / 2) {}
};

// Where a point in the window of one picture lies as seen from another one. Beyond the edges of that other picture is the
// rest of the desktop over there. Outside the first picture, its closest edge counts.
SDL_Point across(const Picture &to, SDL_Point point, SDL_Point window, const Picture &from)
{
    const double width = to.area.right - to.area.left, height = to.area.bottom - to.area.top;
    const Fit local(to.width, to.height, window.x, window.y), remote(width, height, to.width, to.height);
    const double x = to.area.left + std::clamp(((point.x - local.x) / local.scale - remote.x) / remote.scale, 0.0, width - 1);
    const double y = to.area.top + std::clamp(((point.y - local.y) / local.scale - remote.y) / remote.scale, 0.0, height - 1);
    const Fit seen(from.area.right - from.area.left, from.area.bottom - from.area.top, from.width, from.height);
    return {int(std::lround((x - from.area.left) * seen.scale + seen.x)), int(std::lround((y - from.area.top) * seen.scale + seen.y))};
}

// From the press to the release, the viewer where a drag began gets every movement, wherever the pointer goes. It keeps
// sending positions, just beyond its own picture.
bool drag(int x, int y)
{
    POINT point{x, y};
    RECT client{};
    if (!ClientToScreen(tile, &point)) return false;
    const auto under = WindowFromPoint(point);
    if (pictureOf(under) >= 0) target = under;
    const int index = pictureOf(target);
    if (index < 0 || !ScreenToClient(target, &point) || !GetClientRect(target, &client) || !client.right || !client.bottom) return false;

    std::lock_guard lock(areas);
    const auto &from = pictures[own], &to = pictures[index];
    if (IsRectEmpty(&from.area) || IsRectEmpty(&to.area)) return false;
    const auto place = across(to, {int(point.x), int(point.y)}, {int(client.right), int(client.bottom)}, from);
    const auto fits = [](int value) { return short(std::clamp(value, -32768, 32767)); };
    // The minus tells Sunshine that this may lie beyond the picture. Moonlight takes one off the size it is given.
    tools.position(fits(-place.x), fits(-place.y), short(2 - from.width), short(2 - from.height));
    return true;
}

bool event(SDL_Window *window, const SDL_Event &event)
{
    // SDL may replace its window while the decoder starts.
    if (handleOf(window) != tile) show(window);
    const bool pointing = tools.captured() && inFront();
    switch (event.type) {
    case SDL_MOUSEMOTION: {
        if (!pointing || event.motion.which == SDL_TOUCH_MOUSEID) break;
        if (event.motion.state && drag(event.motion.x, event.motion.y)) return true;
        // It may cross to another screen without a click. The viewer over there goes on then.
        POINT point{};
        const int under = GetCursorPos(&point) ? pictureOf(WindowFromPoint(point)) : -1;
        return under >= 0 && under != own;
    }
    case SDL_MOUSEBUTTONDOWN:
        target = tile;
        break;
    case SDL_MOUSEBUTTONUP:
        if (pointing && event.button.which != SDL_TOUCH_MOUSEID) drag(event.button.x, event.button.y);
        break;
    case SDL_MOUSEWHEEL: {
        // Windows may give it to the screen with the keyboard. Over there, it always goes to where the pointer is.
        if (!pointing) break;
        POINT point{};
        if (GetCursorPos(&point) && pictureOf(WindowFromPoint(point)) >= 0)
            tools.scroll(short(event.wheel.preciseY * WHEEL_DELTA), short(event.wheel.preciseX * WHEEL_DELTA));
        return true;
    }
    case SDL_KEYDOWN: {
        // Moonlight's shortcuts for its window mean the one around all screens.
        const auto held = event.key.keysym.mod;
        const auto pressed = [&](SDL_Keycode letter, SDL_Scancode place) {
            return event.key.keysym.sym == letter || event.key.keysym.scancode == place;  // As in Moonlight, for every alphabet.
        };
        const bool resize = pressed(SDLK_x, SDL_SCANCODE_X), minimize = pressed(SDLK_d, SDL_SCANCODE_D);
        if (!together || !(held & KMOD_CTRL) || !(held & KMOD_ALT) || !(held & KMOD_SHIFT) || !(resize || minimize) || !focused(window)) break;
        if (event.key.repeat) return true;
        if (resize) PostMessageW(frame, fullscreen, 0, 0);
        else PostMessageW(frame, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        return true;
    }
    case SDL_WINDOWEVENT:
        // The keyboard went to another screen of the same PC. The sound goes on.
        if (event.window.event != SDL_WINDOWEVENT_FOCUS_LOST || !inFront()) break;
        tools.release();
        return true;
    case SDL_QUIT:
        ending = true;
        break;
    }
    return tools.base.event(window, event);
}

// Screens share one pointer that crosses them, so they always work with positions, also in a game.
void told(const char *message)
try {
    const auto places = Json::parse(message).at("areas").get<std::vector<std::array<int, 4>>>();
    if (places.size() != pictures.size()) return;
    std::lock_guard lock(areas);
    for (size_t i = 0; i < places.size(); ++i) pictures[i].area = {places[i][0], places[i][1], places[i][2], places[i][3]};
} catch (const Json::exception &) { /* The other PC decides what it sends. */ }
}

extern "C" __declspec(dllexport) bool takePlace(const char *request, chubby::Tools &given, chubby::Place &place)
try {
    const auto shown = Json::parse(request);
    std::vector<std::string> displays;
    for (const auto &picture : shown.at("pictures")) {
        pictures.push_back({picture.at("process").get<DWORD>(), picture.at("width").get<int>(), picture.at("height").get<int>(), {}});
        if (pictures.back().process == GetCurrentProcessId()) own = int(pictures.size()) - 1;
        const auto display = picture.at("display").get<std::string>();
        if (std::ranges::find(displays, display) == displays.end()) displays.push_back(display);
    }
    together = shown.at("combined").get<bool>();
    // Together they need one monitor here, otherwise one each.
    if (own < 0 || pictures.size() < 2 || pictures.size() > 8 || displays.size() != (together ? 1 : pictures.size())) return false;
    if (together) maximize = std::exchange(given.fullscreen, false);
    if (own) SDL_SetHint("SDL_AUDIODRIVER", "dummy");
    tools = given;
    place = {show, focused, pointer, event, told};
    return true;
} catch (const Json::exception &) {
    return false;
}
