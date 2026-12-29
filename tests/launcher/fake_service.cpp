// Stands in for ChubbyService.exe beside the real launcher. It plays one short stream with a solid green viewer,
// and records what a person would see on the test monitor: green stream that ends in orange, blue preview, magenta desktop
// or black.
#include <windows.h>
#include <dwmapi.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "dwmapi")
#pragma comment(lib, "gdi32")
#pragma comment(lib, "user32")

using Json = nlohmann::json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

static std::mutex mutex, output;
static Json streams = Json::array(), options = {{"encoder","auto"},{"priority","latency"},{"formats","all"},{"sound","on"},{"render","off"},{"renderWait","5"},{"renderCalm","10"},{"renderUse","30"},{"renderShare","5"},{"renderLate","15"}};
static std::string error, preview, opening;
static bool sharing = false, all = false;
static std::atomic_bool connected = false, fullscreen = true, stopped = false;
static RECT area;
static const std::string peer(64, 'A'), screen(64, 'B');

static void print(const Json &message) {
  std::lock_guard lock(output);
  std::cout << message.dump() << std::endl;
}

static std::string bitmap(int r, int g, int b) {
  constexpr int w = 64, h = 36;
  std::string bytes(54 + w * h * 3, '\0');
  auto put = [&](int at, int value) { std::memcpy(&bytes[at], &value, 4); };
  bytes[0] = 'B'; bytes[1] = 'M';
  put(2, int(bytes.size())); put(10, 54); put(14, 40); put(18, w); put(22, h);
  bytes[26] = 1; bytes[28] = 24;
  for (int i = 0; i < w * h; ++i) { bytes[54 + i * 3] = char(b); bytes[55 + i * 3] = char(g); bytes[56 + i * 3] = char(r); }
  static const char *digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string text;
  for (size_t i = 0; i + 2 < bytes.size(); i += 3) {
    const unsigned n = (unsigned char)bytes[i] << 16 | (unsigned char)bytes[i + 1] << 8 | (unsigned char)bytes[i + 2];
    for (int s = 18; s >= 0; s -= 6) text += digits[n >> s & 63];
  }
  return "data:image/bmp;base64," + text;
}

static HWND window(COLORREF color, RECT r, DWORD style, DWORD extended, const wchar_t *title) {
  static std::atomic_int count = 0;
  const auto name = L"ChubbyLight.Fake" + std::to_wstring(count++);
  WNDCLASSW wc{};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = name.c_str();
  wc.hbrBackground = CreateSolidBrush(color);
  RegisterClassW(&wc);
  return CreateWindowExW(extended, name.c_str(), title, style, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         nullptr, nullptr, wc.hInstance, nullptr);
}

static void pump(Clock::duration time) {
  for (const auto until = Clock::now() + time; Clock::now() < until; std::this_thread::sleep_for(2ms)) {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
  }
}

static void set_stream(bool playing, bool closing, const char *step = "") {
  std::lock_guard lock(mutex);
  Json windows = Json::array();
  if (playing) windows.push_back(GetCurrentProcessId());
  const Json stream = {{"session","s1"},{"peer",peer},{"name","Studio"},{"playing",playing},{"closing",closing},{"windows",windows},{"step",step}};
  streams = Json::array({stream});
}

// The same steps as a real viewer: invisible until its first picture, and one short wait before it closes.
static std::mutex logMutex;
static void play(std::ofstream &log, Clock::time_point start) {
  auto mark = [&](const char *text) {
    std::lock_guard lock(logMutex);
    log << "event " << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count() << " " << text << std::endl;
  };
  set_stream(false, false, "ask");
  pump(300ms);
  set_stream(false, false, "connect");
  print({{"ok",true},{"changed",true}});
  pump(900ms);
  { std::lock_guard lock(mutex); sharing = true; }
  set_stream(false, false, "picture");
  print({{"ok",true},{"changed",true}});
  pump(500ms);
  RECT r = area;
  if (!fullscreen) InflateRect(&r, -(r.right - r.left) / 6, -(r.bottom - r.top) / 6);
  const HWND view = window(RGB(0, 200, 0), r, fullscreen ? WS_POPUP : WS_OVERLAPPEDWINDOW, 0, L"Studio - ChubbyLight");
  SetPropW(view, L"ChubbyLight.Viewer", view);
  BOOL cloak = TRUE;
  DwmSetWindowAttribute(view, DWMWA_CLOAK, &cloak, sizeof(cloak));
  SetWindowPos(view, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  pump(400ms);
  cloak = FALSE;
  DwmSetWindowAttribute(view, DWMWA_CLOAK, &cloak, sizeof(cloak));
  SetForegroundWindow(view);
  mark("first picture");
  set_stream(true, false);
  print({{"ok",true},{"changed",true}});
  pump(1500ms);
  mark(GetForegroundWindow() == view ? "viewer in front" : "viewer without focus");
  // The desktop over there changed since the stream began. Only this picture may come back.
  SetClassLongPtrW(view, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(CreateSolidBrush(RGB(230, 130, 10))));
  InvalidateRect(view, nullptr, TRUE);
  pump(300ms);
  mark("closing");
  set_stream(true, true);
  print({{"ok",true},{"changed",true}});
  const auto until = Clock::now() + 300ms;
  while (!GetPropW(view, L"ChubbyLight.Covered") && Clock::now() < until) std::this_thread::sleep_for(5ms);
  mark(GetPropW(view, L"ChubbyLight.Covered") ? "covered" : "not covered in time");
  RemovePropW(view, L"ChubbyLight.Covered");
  DestroyWindow(view);
  mark("closed");
  pump(500ms);
  {
    std::lock_guard lock(mutex);
    streams = Json::array();
    sharing = false;
  }
  print({{"ok",true},{"changed",true}});
  pump(2000ms);
}

static void record(std::ofstream &log, Clock::time_point start, std::atomic_bool &done) {
  constexpr int w = 80, h = 60;
  HDC source = GetDC(nullptr), dest = CreateCompatibleDC(source);
  BITMAPINFO info{};
  info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
  void *bits = nullptr;
  HBITMAP image = CreateDIBSection(source, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  SelectObject(dest, image);
  SetStretchBltMode(dest, COLORONCOLOR);
  while (!done) {
    const auto at = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
    StretchBlt(dest, 0, 0, w, h, source, area.left, area.top, area.right - area.left, area.bottom - area.top, SRCCOPY);
    GdiFlush();
    std::array<int, 6> count{};  // stream, preview, desktop, black, last picture, launcher
    for (const auto *p = static_cast<const unsigned char *>(bits); p < static_cast<const unsigned char *>(bits) + w * h * 4; p += 4) {
      const int b = p[0], g = p[1], r = p[2];
      ++count[g > 150 && r < 60 && b < 60 ? 0 : b > 90 && b > r + 40 && b > g + 25 ? 1 : r > 80 && b > 80 && g < 60 ? 2 : r + g + b < 24 ? 3 : r > 90 && g > r / 3 && g < r * 3 / 4 && b < r / 3 ? 4 : 5];
    }
    {
      std::lock_guard lock(logMutex);
      log << "frame " << at;
      for (int n : count) log << " " << n * 100 / (w * h);
      log << "\n";
    }
    std::this_thread::sleep_for(4ms);
  }
}

static Json status() {
  std::lock_guard lock(mutex);
  Json screens = Json::array();
  screens.push_back({{"id",screen},{"name","Desk"}});
  if (!sharing) screens.push_back({{"id",std::string(64, 'C')},{"name","Side"}});
  const Json computer = {{"id",peer},{"name","Studio"},{"online",true},{"rule","default"},{"canPreview",true},
                         {"screens",screens},{"sharing",sharing}};
  Json state = {{"ok",true},{"active",true},{"paused",false},{"pauseMinutes",0},{"hive",Json::object()},{"viewers",0},
    {"hosts",true}, {"views",true}, {"computers",Json::array({computer})},
    {"streams",streams},{"joining",""},{"retryJoin",false},{"defaultRule","instant"},{"incoming",Json::array()},{"challenge",""},
    {"attempt",""},{"credentialRejected",false},{"error",error},{"errorPeer",""},{"errorSession",""},{"hostOptions",options}};
  if (!opening.empty()) state["opening"] = {{"id",peer},{"all",false},{"images",{{screen,std::exchange(opening, {})}}}};
  if (!preview.empty()) state["preview"] = {{"id",peer},{"all",all},{"images",{{screen,std::exchange(preview, {})}}}};
  return state;
}

static BOOL CALLBACK find(HMONITOR monitor, HDC, LPRECT, LPARAM name) {
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(monitor, &info) && !wcscmp(info.szDevice, reinterpret_cast<const wchar_t *>(name))) area = info.rcMonitor;
  return TRUE;
}

int main() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  wchar_t device[64]{}, file[MAX_PATH]{};
  GetEnvironmentVariableW(L"CHUBBY_TEST_MONITOR", device, 64);
  GetEnvironmentVariableW(L"CHUBBY_TEST_LOG", file, MAX_PATH);
  EnumDisplayMonitors(nullptr, nullptr, find, reinterpret_cast<LPARAM>(device));
  if (IsRectEmpty(&area) || !file[0]) return 2;
  std::thread stage([&] {
    // Hide whatever is on the test monitor. Any glimpse of this color is the desktop showing through.
    const HWND desktop = window(RGB(160, 0, 160), area, WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"");
    SetWindowPos(desktop, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    pump(200ms);
    const HDC source = GetDC(nullptr);
    const bool tinted = GetPixel(source, area.right - 5, area.top + 5) != RGB(160, 0, 160);
    ReleaseDC(nullptr, source);
    if (tinted) {
      std::ofstream(file) << "tinted\nend" << std::endl;
      return;
    }
    while (!connected && !stopped) pump(5ms);
    if (stopped) return;
    std::ofstream log(file);
    std::atomic_bool done = false;
    const auto start = Clock::now();
    std::thread recorder(record, std::ref(log), start, std::ref(done));
    play(log, start);
    done = true;
    recorder.join();
    log << "end" << std::endl;
  });
  std::string line;
  while (std::getline(std::cin, line)) {
    const auto request = Json::parse(line, nullptr, false);
    const auto op = request.value("op", std::string{});
    if (op == "watch") continue;
    if (op == "status") { print(status()); continue; }
    if (op == "preview") {
      std::lock_guard lock(mutex);
      if (!request.value("screen", std::string{}).empty()) opening = bitmap(40, 90, 220);
      else {
        all = request.value("all", false);
        preview = bitmap(40, 90, 220);
      }
    }
    if (op == "connect") {
      fullscreen = request.value("fullscreen", true);
      set_stream(false, false);
      connected = true;
      print({{"ok",true},{"session","s1"}});
      continue;
    }
    print({{"ok",true}});
  }
  stopped = true;
  stage.join();
  return 0;
}
