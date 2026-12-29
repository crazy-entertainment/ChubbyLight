// The feature "Remote" on the PC that is watched: it adds virtual displays and turns the real screens off meanwhile. When ours
// are gone, Windows returns to its own arrangement, even if this program or the whole PC ends unexpectedly. The service starts this program with a request on its input. It needs the service's rights, because Windows lets
// no ordinary program switch screens while the PC is locked or shows an administrator prompt.
#include <windows.h>
#include <cfgmgr32.h>
#include <winioctl.h>
#include <algorithm>
#include <atomic>
#include <string>
#include <thread>
#include <vector>
#include <nlohmann/json.hpp>
#include "display_target.h"
#include "layout.h"
#include "windows_session.h"

using Json = nlohmann::json;

namespace {
    // SudoVDA protocol 0.2. Query the installed interface without creating a display.
    GUID displayInterface{0xe5bcc234, 0x1e0c, 0x418a, {0xa0, 0xd4, 0xef, 0x8b, 0x75, 0x01, 0x41, 0x4d}};
    constexpr DWORD versionQuery = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x8ff, METHOD_BUFFERED, FILE_ANY_ACCESS);
    constexpr DWORD watchdogQuery = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS);

    HANDLE openAdapter(HANDLE *heartbeat = nullptr)
    {
        constexpr auto flags = CM_GET_DEVICE_INTERFACE_LIST_PRESENT;
        for (int attempt = 0; attempt < 3; ++attempt) {
            ULONG size{};
            if (CM_Get_Device_Interface_List_SizeW(&size, &displayInterface, nullptr, flags) != CR_SUCCESS ||
                size < 2 || size > 65536) break;
            std::vector<wchar_t> paths(size);
            auto result = CM_Get_Device_Interface_ListW(&displayInterface, nullptr, paths.data(), size, flags);
            if (result == CR_BUFFER_SMALL) continue;
            if (result != CR_SUCCESS || !paths.front()) break;
            auto open = [&] {
                return CreateFileW(paths.data(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            };
            auto adapter = open();
            if (heartbeat && adapter != INVALID_HANDLE_VALUE) *heartbeat = open();
            return adapter;
        }
        return INVALID_HANDLE_VALUE;
    }

    template<class T>
    bool query(HANDLE adapter, DWORD code, T &result)
    {
        DWORD received{};
        return DeviceIoControl(adapter, code, nullptr, 0, &result, sizeof(result), &received, nullptr)
            && received == sizeof(result);
    }

    bool compatible(HANDLE adapter)
    {
        struct { BYTE major, minor, patch, test; } version{};
        struct { UINT timeout, remaining; } watchdog{};
        return query(adapter, versionQuery, version) && version.major == 0 && version.minor >= 2
            && query(adapter, watchdogQuery, watchdog) && watchdog.timeout > 0;
    }

    constexpr DWORD addDisplay = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS);
    constexpr DWORD removeDisplay = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS);
    constexpr DWORD ping = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x888, METHOD_BUFFERED, FILE_ANY_ACCESS);

    struct Add {
        remote::Mode mode;
        GUID id;
        char product[14], serial[14];
    };
    struct Added { LUID adapter; UINT id; };
    static_assert(sizeof(Add) == 56 && sizeof(Added) == 12);

    // Always the same ones, so what a crash left behind can be recognised.
    GUID ours(size_t index) { return {0x43484255, 0x4242, 0x594c, {'I', 'G', 'H', 'T', 0, 0, 0, BYTE(index)}}; }

    bool take(HANDLE adapter, size_t index) {
        auto id = ours(index);
        DWORD bytes{};
        return DeviceIoControl(adapter, removeDisplay, &id, sizeof(id), nullptr, 0, &bytes, nullptr);
    }

    void answer(const Json &message) {
        const auto line = message.dump() + "\n";
        DWORD bytes{};
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line.data(), DWORD(line.size()), &bytes, nullptr);
    }

    std::string request() {
        std::string line;
        char next{};
        DWORD bytes{};
        while (line.size() < 65536 && ReadFile(GetStdHandle(STD_INPUT_HANDLE), &next, 1, &bytes, nullptr) && bytes && next != '\n') line += next;
        return next == '\n' ? line : std::string{};
    }

    // The service keeps writing for as long as it wants the displays. If it hangs or dies, the screens come back.
    bool connected(ULONGLONG &last) {
        const auto pipe = GetStdHandle(STD_INPUT_HANDLE);
        DWORD bytes{};
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &bytes, nullptr)) return false;
        while (bytes) {
            char buffer[256];
            DWORD count{};
            if (!ReadFile(pipe, buffer, std::min(bytes, DWORD(sizeof(buffer))), &count, nullptr) || !count) return false;
            bytes -= count;
            last = GetTickCount64();
        }
        return GetTickCount64() - last < 6000;
    }

    bool parentClosed() {
        DWORD count{};
        return !PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &count, nullptr) && GetLastError() == ERROR_BROKEN_PIPE;
    }

    Json screens(const std::vector<remote::Display> &displays) {
        auto list = Json::array();
        for (const auto &display : displays)
            list.push_back({{"adapter",{display.adapter.LowPart,display.adapter.HighPart}},{"id",display.id},
                            {"name","Virtual display " + std::to_string(list.size() + 1)}});
        return {{"screens",list}};
    }

    // Adds the displays and keeps them until the service lets go. False if they never appeared.
    bool present(HANDLE adapter, HANDLE heartbeat, std::vector<remote::Display> &displays, const remote::Layout &others) {
        ULONGLONG last = GetTickCount64();
        auto add = [&](size_t i) {
            Add request{displays[i].mode, ours(i), "ChubbyLight", "CL-Remote-1"};
            request.mode.fps *= 1000; // SudoVDA takes millihertz.
            request.serial[10] = char('1' + i);
            Added result{};
            DWORD bytes{};
            if (!DeviceIoControl(adapter, addDisplay, &request, sizeof(request), &result, sizeof(result),
                                 &bytes, nullptr) || bytes != sizeof(result)) return false;
            displays[i].adapter = result.adapter;
            displays[i].id = result.id;
            return true;
        };

        bool ready = false;
        try {
            // Start pinging before adding more outputs or waiting for Windows to apply the layout.
            std::atomic<bool> alive{add(0)};
            std::thread watchdog([&] {
                DWORD count{};
                while (alive && connected(last) &&
                       DeviceIoControl(heartbeat, ping, nullptr, 0, nullptr, 0, &count, nullptr)) Sleep(200);
                alive = false;
            });
            try {
                for (size_t i = 1; alive && i < displays.size(); ++i) if (!add(i)) alive = false;
                for (auto lost = GetTickCount64(); alive; Sleep(ready ? 200 : 50)) {
                    if (ready && !chubby::desktop_reachable()) {
                        lost = GetTickCount64();
                        continue;
                    }
                    const bool active = remote::arranged(remote::query(), others, displays);
                    if (!active && ready && !others.paths.empty()) break;
                    if (!active && !remote::arrange(others, displays)) {
                        // Windows needs a moment to notice a new display, or takes it back when a monitor switches on.
                        if (GetTickCount64() - lost > 15000) break;
                        continue;
                    }
                    lost = GetTickCount64();
                    if (!ready) answer(screens(displays));
                    ready = true;
                }
            } catch (...) { /* Tell the service and put the screens back. */ }
            if (ready && !parentClosed()) {
                // A lost display must end the stream before the real screens return.
                answer({{"lost",true}});
                for (int i = 0; i < 40 && !parentClosed(); ++i) Sleep(100);
            }
            alive = false;
            watchdog.join();
        } catch (...) { /* Take away what was added. */ }
        for (size_t i = 0; i < displays.size(); ++i) take(adapter, i);
        return ready;
    }

    void show(const Json &request) {
        std::vector<remote::Display> displays;
        for (const auto &order : request.at("orders"))
            displays.push_back({{order.at("width").get<UINT>(), order.at("height").get<UINT>(), order.at("fps").get<UINT>()}});
        const bool valid = !displays.empty() && displays.size() <= chubby::capture_slots &&
                           std::ranges::all_of(displays, [](const auto &display) { return display.mode.valid(); });
        // An add on a synchronous device handle must not block the watchdog.
        HANDLE heartbeat = INVALID_HANDLE_VALUE;
        const auto adapter = openAdapter(&heartbeat);
        const bool usable = adapter != INVALID_HANDLE_VALUE && heartbeat != INVALID_HANDLE_VALUE && compatible(adapter);
        bool left = false;
        for (size_t i = 0; usable && i < chubby::capture_slots; ++i) left |= take(adapter, i);
        if (left) Sleep(2000);
        const auto before = remote::query();
        const bool beside = request.at("beside").get<bool>();
        bool shown = false;
        // "Your screens will stay on" was promised, so never carry on without knowing them.
        if (valid && usable && (!beside || !before.paths.empty())) {
            shown = present(adapter, heartbeat, displays, beside ? before : remote::Layout{});
            // Windows does this by itself. The next one must not start before it has finished.
            for (int i = 0; i < 20 && !remote::arranged(remote::query(), before, {}); ++i) {
                if (i % 4 == 3) remote::putBack();
                Sleep(250);
            }
        }
        if (heartbeat != INVALID_HANDLE_VALUE) CloseHandle(heartbeat);
        if (adapter != INVALID_HANDLE_VALUE) CloseHandle(adapter);
        if (!shown) answer({{"reason",usable ? "failed" : "driver"}});
    }
}

int wmain() try {
    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE) return 1;
    const auto wish = Json::parse(request());
    // A previous helper may still be putting the screens back.
    const auto mutex = CreateMutexW(nullptr, FALSE, L"Local\\ChubbyLight.DisplaySession");
    const auto wait = mutex ? WaitForSingleObject(mutex, 15000) : WAIT_FAILED;
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) return 1;
    show(wish);
    return 0;
} catch (const std::exception &) { return 1; }
