#include "Desktop.h"
#include <windows.h>
#include <shobjidl.h>
#include <memory>
#include <type_traits>
#include <vector>
#include <wrl/client.h>

namespace chubby::desktop {
static GUID origin{}, own{};

namespace {
struct Desktops {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> manager;
    Desktops()
    {
        CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager));
    }
    ~Desktops()
    {
        manager.Reset();
        if (SUCCEEDED(initialized)) CoUninitialize();
    }
    // Nothing for a window that belongs to no desktop, or to all of them.
    GUID of(HWND window) const
    {
        GUID id{};
        return manager && SUCCEEDED(manager->GetWindowDesktopId(window, &id)) ? id : GUID{};
    }
    bool here(HWND window) const
    {
        BOOL here = FALSE;
        return manager && SUCCEEDED(manager->IsWindowOnCurrentVirtualDesktop(window, &here)) && here;
    }
    bool move(HWND window, const GUID &to) const { return manager && SUCCEEDED(manager->MoveWindowToDesktop(window, to)); }
};

// Only one stream of this user at a time.
struct Turn {
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\ChubbyLight.Desktops");
    const DWORD got = WaitForSingleObject(mutex, 1500);
    explicit operator bool() const { return got == WAIT_OBJECT_0 || got == WAIT_ABANDONED; }
    ~Turn()
    {
        if (*this) ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
};

template<class Done>
bool wait(DWORD most, Done done)
{
    for (const auto until = GetTickCount64() + most; !done(); Sleep(5)) {
        for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&message);
        if (GetTickCount64() > until) return false;
    }
    return true;
}

// Only a window can say which desktop the user is looking at. Nobody sees this one.
struct Marker {
    const HWND window = CreateWindowExW(WS_EX_APPWINDOW, L"STATIC", L"ChubbyLight", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
    GUID desktop{};
    explicit Marker(const Desktops &desktops)
    {
        SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        wait(500, [&] { return (desktop = desktops.of(window)) != GUID{}; });
    }
    ~Marker() { DestroyWindow(window); }
};

void send(const std::vector<WORD> &keys, bool down)
{
    std::vector<INPUT> list;
    for (const auto key : keys) {
        const bool extended = key == VK_LWIN || key == VK_RWIN || key == VK_RCONTROL || key == VK_RMENU || key == VK_LEFT || key == VK_RIGHT;
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = key;
        input.ki.dwFlags = (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
        list.push_back(input);
    }
    if (!list.empty()) SendInput(UINT(list.size()), list.data(), sizeof(INPUT));
}

void press(WORD key)
{
    // The keys of our own shortcut may still be down, and then this would be another one.
    std::vector<WORD> held;
    for (const WORD other : {VK_LSHIFT, VK_RSHIFT, VK_LMENU, VK_RMENU, VK_RWIN, VK_RCONTROL})
        if (GetAsyncKeyState(other) < 0) held.push_back(other);
    send(held, false);
    send({VK_LWIN, VK_LCONTROL, key}, true);
    send({key, VK_LCONTROL, VK_LWIN}, false);
}

// The launcher, and our marker. A stream has the name of its PC in front.
bool ours(HWND window)
{
    wchar_t name[16]{};
    GetWindowTextW(window, name, int(std::size(name)));
    return !wcscmp(name, L"ChubbyLight");
}

bool inhabited(const Desktops &desktops, HWND window)
{
    struct Search { const Desktops &desktops; HWND window; bool found; } search{desktops, window, false};
    EnumWindows([](HWND other, LPARAM data) -> BOOL {
        auto &search = *reinterpret_cast<Search *>(data);
        search.found = other != search.window && IsWindowVisible(other) && search.desktops.of(other) == own && !ours(other);
        return !search.found;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
}

bool entered() { return own != GUID{}; }

void enter(HWND window)
{
    if (!ours(GetForegroundWindow())) return;
    const Turn turn;
    const Desktops desktops;
    if (!turn) return;
    {
        const Marker before(desktops);
        if (before.desktop == GUID{}) return;
        press('D');
        if (!wait(1000, [&] { return !desktops.here(before.window); })) return;
        origin = before.desktop;
    }
    const Marker now(desktops);
    if (now.desktop == GUID{} || now.desktop == origin || !desktops.move(window, now.desktop)) return;
    own = now.desktop;
    SetPropW(window, away, reinterpret_cast<HANDLE>(1));
}

void leave(HWND window, bool wanted)
{
    if (!entered()) return;
    const Turn turn;
    const Desktops desktops;
    const std::unique_ptr<std::remove_pointer_t<HWND>, void (*)(HWND)> over(window, [](HWND window) { RemovePropW(window, away); });
    if (!turn) return;
    if (!desktops.here(window)) {
        if (!wanted) return;
        SetForegroundWindow(window);  // Windows refuses unless the user has just told the launcher to end it.
        if (!wait(500, [&] { return desktops.here(window); })) return;
    }
    const Marker left(desktops);
    if (left.desktop != own || inhabited(desktops, window)) return;
    desktops.move(window, origin);  // If the user has closed that one, the window goes where Windows takes it.
    if (!desktops.here(left.window)) return;
    press(VK_F4);
    // Windows takes what is left on a desktop to the one beside it. Before that, going anywhere would close another one.
    if (!wait(1000, [&] { return desktops.of(left.window) != own; })) return;
    own = {};
    SetForegroundWindow(window);
    wait(500, [&] { return desktops.here(window); });
}

void turn(bool right, const std::vector<unsigned short> &held)
{
    const WORD arrow = right ? VK_RIGHT : VK_LEFT;
    send(held, true);
    send({arrow}, true);
    send({arrow}, false);
}

void follow(HWND window, HWND other)
{
    const Desktops desktops;
    if (const auto there = desktops.of(other); there != GUID{} && there != desktops.of(window)) desktops.move(window, there);
}

void settle() { const Turn turn; }
}
