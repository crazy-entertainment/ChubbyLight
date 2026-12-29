#include "screens.h"
#include "identity.h"
#include <algorithm>
#include <cstdlib>
#include <dxgi.h>
#include <wrl/client.h>

namespace chubby {
  std::vector<Screen> active_screens() {
    DISPLAYCONFIG_PATH_INFO paths[32];
    DISPLAYCONFIG_MODE_INFO modes[64];
    UINT32 count = 32, size = 64;
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &count, paths, &size, modes, nullptr) != ERROR_SUCCESS) return {};
    std::vector<Screen> screens;
    for (UINT i = 0; i < count; ++i) {
      const auto &path = paths[i];
      const auto &dest = path.targetInfo;
      const auto idx = path.sourceInfo.modeInfoIdx;
      DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
      DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
      target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), dest.adapterId, dest.id};
      if (idx >= size || modes[idx].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE ||
          !DisplayTarget::source(path, source) || DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS ||
          !target.monitorDevicePath[0]) continue;
      if (std::ranges::any_of(screens, [&](const Screen &other) {
            return !std::wcscmp(other.target.output.name, source.viewGdiDeviceName);
          })) continue;  // A mirrored pair has only one capture surface.
      const auto &mode = modes[idx].sourceMode;
      Screen screen{};
      screen.area = {mode.position.x, mode.position.y, mode.position.x + LONG(mode.width), mode.position.y + LONG(mode.height)};
      screen.target.output = {dest.adapterId, dest.id, {}};
      wcscpy_s(screen.target.output.name, source.viewGdiDeviceName);
      wcscpy_s(screen.target.monitor, target.monitorDevicePath);
      const auto pathBytes = std::wcslen(target.monitorDevicePath) * sizeof(wchar_t);
      screen.id = digest({reinterpret_cast<const char *>(target.monitorDevicePath), pathBytes});
      char label[256]{};
      if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, target.monitorFriendlyDeviceName, -1,
                              label, sizeof(label), nullptr, nullptr) > 1) screen.title = label;
      if (screen.primary()) screens.insert(screens.begin(), std::move(screen));
      else screens.push_back(std::move(screen));
    }
    if (screens.empty() || !screens.front().primary()) return {};
    return screens;
  }

  LUID graphics_card(const wchar_t *screen) {
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> card;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return {};
    for (UINT i = 0; factory->EnumAdapters1(i, card.ReleaseAndGetAddressOf()) == S_OK; ++i) {
      Microsoft::WRL::ComPtr<IDXGIOutput> output;
      for (UINT j = 0; card->EnumOutputs(j, output.ReleaseAndGetAddressOf()) == S_OK; ++j) {
        DXGI_OUTPUT_DESC shown{};
        DXGI_ADAPTER_DESC1 info{};
        if (SUCCEEDED(output->GetDesc(&shown)) && !std::wcscmp(shown.DeviceName, screen) && SUCCEEDED(card->GetDesc1(&info)))
          return info.AdapterLuid;
      }
    }
    return {};
  }
}
