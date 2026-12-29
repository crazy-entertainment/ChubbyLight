#include "admission.h"
#include "src/platform/windows/display.h"

namespace chubby {
  // Sunshine repeats its encoder test, which takes seconds, after every change to the graphics setup. That includes a
  // screen that comes or goes, such as a virtual display. But only the card and its driver decide what can be encoded.
  // So keep a device on the card. Windows ends it for good once the card is gone, restarted or got another driver.
  // As long as it lives, the last test still holds.
  bool same_graphics_card(IDXGIFactory1 *factory) {
    static platf::dxgi::device_t device;
    static LUID tested{};
    platf::dxgi::adapter_t card;
    platf::dxgi::adapter_t::pointer next = nullptr;
    unsigned cards = 0;
    for (UINT i = 0; factory && factory->EnumAdapters1(i, &next) == S_OK; ++i) {
      platf::dxgi::adapter_t adapter{next};
      platf::dxgi::output_t::pointer screen = nullptr;
      if (adapter->EnumOutputs(0, &screen) != S_OK) continue;
      screen->Release();
      ++cards;
      card = std::move(adapter);
    }
    DXGI_ADAPTER_DESC1 now{};
    // With screens on several cards, the test also decides between them.
    if (cards != 1 || FAILED(card->GetDesc1(&now))) {
      device.reset();
      return false;
    }
    if (device && now.AdapterLuid.LowPart == tested.LowPart && now.AdapterLuid.HighPart == tested.HighPart &&
        device->GetDeviceRemovedReason() == S_OK) return true;
    device.reset();
    tested = now.AdapterLuid;
    if (FAILED(D3D11CreateDevice(card.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)))
      device.release();
    return false;
  }
}
