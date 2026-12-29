#include "admission.h"
#include "core/encoder_choice.h"
#include "src/config.h"
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <atomic>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace chubby {
  // What the user chose, see service/host_options.cpp. Sunshine doesn't know these lines of its settings.
  static int chosen(const std::string &name) {
    std::ifstream file(config::sunshine.config_file);
    for (std::string line; std::getline(file, line);) if (line.starts_with(name + " = ")) return std::atoi(line.c_str() + name.size() + 3);
    return 0;
  }

  static std::atomic<int> sent = 0, fresh = 0, late = 0;
  static std::atomic<bool> processor = false, possible = true;

  bool processor_encodes(bool able) {
    possible = able;
    return able && processor;
  }

  void picture_sent(std::uint16_t took) {
    ++sent;
    if (took) ++fresh;
    static const int longest = chosen("render_late") * 10;
    if (took > longest) ++late;
  }

  // Whether this is one of our hosts. Each shows another screen.
  static bool ours(DWORD id) {
    wchar_t own[MAX_PATH], other[MAX_PATH];
    DWORD size = MAX_PATH, length = MAX_PATH;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    const bool same = process && QueryFullProcessImageNameW(GetCurrentProcess(), 0, own, &size) &&
                      QueryFullProcessImageNameW(process, 0, other, &length) && !_wcsicmp(own, other);
    if (process) CloseHandle(process);
    return same;
  }

  // How much of our card's encoder other programs used since the last time. Windows' task manager gets it from the same place. A card may have
  // several encoders, and the busiest counts.
  static int taken_by_others() {
    static PDH_HQUERY query = nullptr;
    static PDH_HCOUNTER counter = nullptr;
    if (!query && (PdhOpenQueryW(nullptr, 0, &query) || PdhAddEnglishCounterW(query, L"\\GPU Engine(*engtype_Video*)\\Utilization Percentage", 0, &counter))) return 0;
    DWORD size = 0, count = 0;
    if (PdhCollectQueryData(query) || PdhGetFormattedCounterArrayW(counter, PDH_FMT_LONG, &size, &count, nullptr) != PDH_STATUS(PDH_MORE_DATA)) return 0;
    std::vector<BYTE> data(size);
    const auto items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(data.data());
    if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_LONG, &size, &count, items)) return 0;
    static std::wstring card;  // The one we used last, also while the processor encodes.
    std::map<std::wstring, long> engines;
    for (DWORD i = 0; i < count; ++i) {
      // Such as pid_6612_luid_0x00000000_0x000150e0_phys_0_eng_6_engtype_VideoEncode. AMD calls the whole thing a codec.
      const std::wstring name = items[i].szName;
      const auto from = name.find(L"_luid_"), engine = name.find(L"_eng_"), kind = name.find(L"_engtype_");
      if (from == name.npos || engine == name.npos || kind == name.npos) continue;
      const auto type = name.substr(kind + 9);
      if (!type.starts_with(L"VideoEncode") && !type.starts_with(L"Video Codec")) continue;
      const auto program = wcstoul(name.c_str() + 4, nullptr, 10);
      if (program == GetCurrentProcessId()) card = name.substr(from, engine - from + 1);
      else if (!items[i].FmtValue.CStatus && items[i].FmtValue.longValue > 0 && !ours(program)) engines[name.substr(from)] += items[i].FmtValue.longValue;
    }
    long most = 0;
    for (const auto &[engine, used] : engines) if (!card.empty() && engine.starts_with(card)) most = std::max(most, used);
    return int(most);
  }

  // A game, most likely. A maximized window keeps its title bar and leaves the taskbar free.
  static bool fullscreen() {
    const HWND front = GetForegroundWindow();
    wchar_t type[32]{};
    RECT window{};
    MONITORINFO monitor{sizeof(monitor)};
    if (!front || !GetClassNameW(front, type, 32) || !wcscmp(type, L"WorkerW") || !wcscmp(type, L"Progman") ||
        (GetWindowLongW(front, GWL_STYLE) & WS_CAPTION) == WS_CAPTION || !GetWindowRect(front, &window) ||
        !GetMonitorInfoW(MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
    const auto &all = monitor.rcMonitor;
    return window.left <= all.left && window.top <= all.top && window.right >= all.right && window.bottom >= all.bottom;
  }

  void choose_encoder(bool streaming) {
    static const bool allowed = chosen("render");
    static const EncoderLimits limits{chosen("render_share"), chosen("render_use"), chosen("render_wait"), chosen("render_calm")};
    static EncoderChoice choice(limits);
    static ULONGLONG since = 0;
    static bool careful = false;
    if (GetTickCount64() - since < 1000) return;
    since = GetTickCount64();
    EncoderChoice::Second now{sent.exchange(0), fresh.exchange(0), late.exchange(0)};
    if (!streaming || !allowed || !possible) {
      choice = limits;
      processor = careful = false;
      return;
    }
    // Asking costs a little, so only if something is wrong, and for as long as the processor helps out.
    if (now.late) careful = true;
    if (careful) now.others = taken_by_others();
    if (!now.late && !now.others && !processor) careful = false;
    now.game = fullscreen();
    // The viewers say so a second before, so nobody wonders why the picture stands still.
    static bool announced = false;
    const bool next = choice.update(now);
    announced = next != processor && !announced;
    if (announced) encoder_wanted(next);
    else processor = next;
  }
}
