#pragma once

#include <windows.h>
#include <cwchar>
#include <string_view>

namespace chubby {
  // The most screens one session can show. Each has a host of its own with its own ports.
  constexpr unsigned capture_slots = 8;
  // A test on loopback stays below the ports of an installed ChubbyLight, which listens in all networks.
  constexpr bool loopback(std::string_view address) { return address.starts_with("127."); }
  constexpr unsigned short capture_port(unsigned slot, std::string_view address) {
    // Each host uses offsets -5 through +21. Leave the Hive ports above slot zero alone.
    return static_cast<unsigned short>(48989 - 32 * (slot + (loopback(address) ? capture_slots : 0)));
  }

  // One output of a graphics card. Windows can give its number to another screen after a hotplug, so match all of it.
  struct DisplayTarget {
    LUID adapter;
    UINT id;
    wchar_t name[CCHDEVICENAME];

    bool same_output(const DisplayTarget &other) const {
      return id == other.id && adapter.LowPart == other.adapter.LowPart && adapter.HighPart == other.adapter.HighPart;
    }

    bool matches(const DISPLAYCONFIG_PATH_INFO &path) const {
      const auto &target = path.targetInfo;
      return target.id == id && target.adapterId.LowPart == adapter.LowPart &&
             target.adapterId.HighPart == adapter.HighPart;
    }

    static bool source(const DISPLAYCONFIG_PATH_INFO &path, DISPLAYCONFIG_SOURCE_DEVICE_NAME &info) {
      info.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(info),
                     path.sourceInfo.adapterId, path.sourceInfo.id};
      return DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS;
    }
  };
  static_assert(sizeof(DisplayTarget) == 76);

  // The screen a host shows, bound to the monitor on that output. A blank one stands for the main screen.
  struct CaptureTarget {
    DisplayTarget output{};
    wchar_t monitor[128]{};

    bool active() const {
      if (!monitor[0] || monitor[127] || !output.name[0] || output.name[CCHDEVICENAME-1]) return false;
      DISPLAYCONFIG_PATH_INFO paths[32];
      DISPLAYCONFIG_MODE_INFO modes[64];
      UINT32 count = 32, size = 64;
      if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &count, paths, &size, modes, nullptr) != ERROR_SUCCESS)
        return false;
      for (UINT i = 0; i < count; ++i) {
        if (!output.matches(paths[i])) continue;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), output.adapter, output.id};
        return output.source(paths[i], source) && !std::wcscmp(output.name, source.viewGdiDeviceName) &&
               DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS && !_wcsicmp(monitor, target.monitorDevicePath);
      }
      return false;
    }
  };
  static_assert(sizeof(CaptureTarget) == 332);
}
