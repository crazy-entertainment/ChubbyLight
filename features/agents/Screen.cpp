#include "Screen.h"
#include "Text.h"
#include <shlobj.h>
#include <dwmapi.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

using nlohmann::json;
using Microsoft::WRL::ComPtr;

namespace screen {
    namespace {
        // How much smaller a picture must get so that Claude sees it as it is. It would shrink a larger one itself, and then
        // its positions no longer fit. The rule is from Anthropic's documentation, "Coordinates and bounding boxes".
        double fitting(int width, int height) {
            const auto tiles = [](double size) { return int(std::ceil(size / 28)); };
            for (double scale = 1;; scale *= 0.998) {
                const auto w = std::floor(width * scale), h = std::floor(height * scale);
                if (tiles(w) <= 56 && tiles(h) <= 56 && tiles(w) * tiles(h) <= 1568) return scale;
            }
        }

        void check(bool ok, const char *what) { if (!ok) throw std::runtime_error(what); }

        void needDesktop() {
            const auto desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_SWITCHDESKTOP);
            if (desktop) CloseDesktop(desktop);
            check(desktop != nullptr, "This PC is locked or shows an administrator prompt. Commands and files still work, the screen doesn't");
        }

        struct Monitor {
            RECT area;
            bool main;
            int width() const { return area.right - area.left; }
            int height() const { return area.bottom - area.top; }
            double scale() const { return fitting(width(), height()); }
        };

        // The main one first, then from left to right.
        std::vector<Monitor> monitors() {
            std::vector<Monitor> all;
            EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM list) -> BOOL {
                MONITORINFO info{sizeof(info)};
                if (GetMonitorInfoW(monitor, &info)) reinterpret_cast<std::vector<Monitor> *>(list)->push_back({info.rcMonitor, bool(info.dwFlags & MONITORINFOF_PRIMARY)});
                return TRUE;
            }, reinterpret_cast<LPARAM>(&all));
            std::ranges::sort(all, {}, [](const Monitor &m) { return std::tuple(!m.main, m.area.left, m.area.top); });
            return all;
        }

        Monitor chosen(const json &request) {
            const auto all = monitors();
            const auto number = request.value("screen", 1);
            check(number >= 1 && size_t(number) <= all.size(), "This PC has no screen with that number");
            return all[size_t(number) - 1];
        }

        std::string encoded(HBITMAP bitmap) {
            ComPtr<IWICImagingFactory> factory;
            ComPtr<IWICBitmap> source;
            ComPtr<IWICBitmapEncoder> encoder;
            ComPtr<IWICBitmapFrameEncode> frame;
            ComPtr<IPropertyBag2> options;
            ComPtr<IStream> stream;
            stream.Attach(SHCreateMemStream(nullptr, 0));
            PROPBAG2 quality{};
            quality.pstrName = const_cast<wchar_t *>(L"ImageQuality");
            VARIANT value{};
            value.vt = VT_R4;
            value.fltVal = 0.9f;
            STATSTG size{};
            check(stream && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
                  SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapIgnoreAlpha, &source)) &&
                  SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) &&
                  SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, &options)) &&
                  SUCCEEDED(options->Write(1, &quality, &value)) && SUCCEEDED(frame->Initialize(options.Get())) &&
                  SUCCEEDED(frame->WriteSource(source.Get(), nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit()) &&
                  SUCCEEDED(stream->Stat(&size, STATFLAG_NONAME)) && SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr)), "Cannot make a picture");
            std::vector<BYTE> bytes(size_t(size.cbSize.QuadPart));
            ULONG read = 0;
            DWORD length = 0;
            check(SUCCEEDED(stream->Read(bytes.data(), ULONG(bytes.size()), &read)) &&
                  CryptBinaryToStringA(bytes.data(), read, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &length), "Cannot make a picture");
            std::string text(length, '\0');
            CryptBinaryToStringA(bytes.data(), read, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, text.data(), &length);
            text.resize(length);
            return text;
        }

        // Windows with a title that can be seen, the front one first.
        json windows(const Monitor &monitor) {
            struct Search { const Monitor &monitor; json list = json::array(); } search{monitor};
            EnumWindows([](HWND window, LPARAM data) -> BOOL {
                auto &[area, list] = *reinterpret_cast<Search *>(data);
                wchar_t title[256];
                RECT place{}, common;
                int cloaked = 0;
                if (!IsWindowVisible(window) || IsIconic(window) || !GetWindowTextW(window, title, 256) ||
                    (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) ||
                    FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &place, sizeof(place))) ||
                    !IntersectRect(&common, &place, &area.area)) return TRUE;
                const auto scaled = [&](LONG value) { return int(value * area.scale()); };
                list.push_back({{"title",narrow(title)},{"front",window == GetForegroundWindow()},
                                {"area",{scaled(common.left - area.area.left), scaled(common.top - area.area.top), scaled(common.right - common.left), scaled(common.bottom - common.top)}}});
                return list.size() < 40;
            }, reinterpret_cast<LPARAM>(&search));
            return std::move(search.list);
        }

        void send(INPUT input) { check(SendInput(1, &input, sizeof(input)) == 1, "Windows didn't accept the input"); }

        void key(WORD code, wchar_t character, bool up) {
            INPUT input{};
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = code;
            input.ki.wScan = character ? WORD(character) : WORD(MapVirtualKeyW(code, MAPVK_VK_TO_VSC));
            const bool extended = (code >= VK_PRIOR && code <= VK_DOWN) || code == VK_INSERT || code == VK_DELETE || code == VK_LWIN || code == VK_APPS;
            input.ki.dwFlags = (character ? KEYEVENTF_UNICODE : 0) | (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (up ? KEYEVENTF_KEYUP : 0);
            send(input);
        }

        void mouse(DWORD flags, int amount = 0) {
            INPUT input{};
            input.type = INPUT_MOUSE;
            input.mi.dwFlags = flags;
            input.mi.mouseData = DWORD(amount);
            send(input);
        }

        // The high byte is 1 if this character needs Shift, as in VkKeyScan.
        WORD code(const std::string &name) {
            constexpr std::pair<const char *, WORD> names[] = {
                {"ctrl",VK_CONTROL}, {"control",VK_CONTROL}, {"shift",VK_SHIFT}, {"alt",VK_MENU}, {"win",VK_LWIN}, {"enter",VK_RETURN}, {"return",VK_RETURN},
                {"tab",VK_TAB}, {"esc",VK_ESCAPE}, {"escape",VK_ESCAPE}, {"space",VK_SPACE}, {"backspace",VK_BACK}, {"delete",VK_DELETE}, {"insert",VK_INSERT},
                {"home",VK_HOME}, {"end",VK_END}, {"pageup",VK_PRIOR}, {"pagedown",VK_NEXT}, {"up",VK_UP}, {"down",VK_DOWN}, {"left",VK_LEFT}, {"right",VK_RIGHT},
                {"menu",VK_APPS}, {"printscreen",VK_SNAPSHOT}, {"plus",VK_OEM_PLUS}, {"minus",VK_OEM_MINUS}};
            for (const auto &[known, value] : names) if (name == known) return value;
            if (name.size() >= 2 && name[0] == 'f' && isdigit(static_cast<unsigned char>(name[1])))
                if (const int number = std::atoi(name.c_str() + 1); number >= 1 && number <= 24) return WORD(VK_F1 + number - 1);
            if (const auto text = wide(name); text.size() == 1)
                if (const auto found = VkKeyScanW(text[0]); found != -1) return WORD(found);
            throw std::runtime_error("There is no key " + name);
        }

        void press(std::string names) {
            std::ranges::transform(names, names.begin(), [](unsigned char c) { return char(tolower(c)); });
            std::vector<WORD> keys;
            for (size_t start = 0; start < names.size();) {
                const auto end = std::min(names.find('+', start), names.size());
                const auto found = code(names.substr(start, end - start));
                if (HIBYTE(found) & 1) keys.push_back(VK_SHIFT);
                keys.push_back(LOBYTE(found));
                start = end + 1;
            }
            size_t down = 0;
            const struct Release {
                const std::vector<WORD> &keys;
                size_t &down;
                ~Release() { while (down) try { key(keys[--down], 0, true); } catch (const std::exception &) {} }
            } release{keys, down};
            for (const auto code : keys) {
                key(code, 0, false);
                ++down;
                Sleep(20);
            }
        }

        void type(const std::string &text) {
            for (const auto c : wide(text)) {
                if (c == L'\r') continue;
                const WORD special = c == L'\n' ? VK_RETURN : c == L'\t' ? VK_TAB : 0;
                key(special, special ? 0 : c, false);
                key(special, special ? 0 : c, true);
                Sleep(3);
            }
        }

        // Windows silently drops input for a window with more rights than ours.
        bool stronger(HWND window) {
            DWORD id = 0, size = 0, own = 0, theirs = 0;
            GetWindowThreadProcessId(window, &id);
            const auto level = [&](HANDLE process, DWORD &result) {
                HANDLE token = nullptr;
                alignas(TOKEN_MANDATORY_LABEL) BYTE data[64];
                if (!process || !OpenProcessToken(process, TOKEN_QUERY, &token)) return false;
                const bool known = GetTokenInformation(token, TokenIntegrityLevel, data, sizeof(data), &size);
                CloseHandle(token);
                if (known) result = *GetSidSubAuthority(reinterpret_cast<TOKEN_MANDATORY_LABEL *>(data)->Label.Sid, 0);
                return known;
            };
            const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
            const bool known = level(process, theirs) && level(GetCurrentProcess(), own);
            if (process) CloseHandle(process);
            return id && (!known || theirs > own);
        }

        void activate(const std::string &title) {
            struct Search { std::wstring part; HWND found; } search{wide(title), nullptr};
            EnumWindows([](HWND window, LPARAM data) -> BOOL {
                auto &wanted = *reinterpret_cast<Search *>(data);
                wchar_t name[256];
                if (!IsWindowVisible(window) || !GetWindowTextW(window, name, 256) || !StrStrIW(name, wanted.part.c_str())) return TRUE;
                wanted.found = window;
                return FALSE;
            }, reinterpret_cast<LPARAM>(&search));
            check(search.found, "No window has this title");
            if (IsIconic(search.found)) ShowWindow(search.found, SW_RESTORE);
            // Windows only lets a program do this that just got input.
            key(VK_MENU, 0, false);
            SetForegroundWindow(search.found);
            key(VK_MENU, 0, true);
            for (int i = 0; i < 20 && GetForegroundWindow() != search.found; ++i) Sleep(50);
            check(GetForegroundWindow() == search.found, "Windows didn't bring this window to the front. Click it instead");
        }
    }

    json look(const json &request) {
        needDesktop();
        const auto monitor = chosen(request);
        const auto scale = monitor.scale();
        auto part = monitor.area;
        if (request.contains("area")) {
            const auto area = request.at("area").get<std::vector<double>>();
            check(area.size() == 4 && area[2] > 0 && area[3] > 0, "An area is left, top, width and height");
            const RECT wanted{part.left + LONG(area[0] / scale), part.top + LONG(area[1] / scale),
                              part.left + LONG((area[0] + area[2]) / scale), part.top + LONG((area[1] + area[3]) / scale)};
            check(IntersectRect(&part, &wanted, &monitor.area), "This area is outside the screen");
        }
        const int w = part.right - part.left, h = part.bottom - part.top;
        const auto size = fitting(w, h);
        const int width = std::max(1, int(w * size)), height = std::max(1, int(h * size));
        const auto source = GetDC(nullptr);
        const auto target = CreateCompatibleDC(source);
        const auto bitmap = CreateCompatibleBitmap(source, width, height);
        const auto before = SelectObject(target, bitmap);
        SetStretchBltMode(target, HALFTONE);
        SetBrushOrgEx(target, 0, 0, nullptr);
        const bool copied = StretchBlt(target, 0, 0, width, height, source, part.left, part.top, w, h, SRCCOPY | CAPTUREBLT);
        CURSORINFO pointer{sizeof(pointer)};
        ICONINFO shape{};
        if (GetCursorInfo(&pointer) && (pointer.flags & CURSOR_SHOWING) && GetIconInfo(pointer.hCursor, &shape)) {
            DrawIconEx(target, int((pointer.ptScreenPos.x - part.left) * size) - int(shape.xHotspot), int((pointer.ptScreenPos.y - part.top) * size) - int(shape.yHotspot),
                       pointer.hCursor, 0, 0, 0, nullptr, DI_NORMAL | DI_DEFAULTSIZE);
            if (shape.hbmMask) DeleteObject(shape.hbmMask);
            if (shape.hbmColor) DeleteObject(shape.hbmColor);
        }
        SelectObject(target, before);
        DeleteDC(target);
        ReleaseDC(nullptr, source);
        std::string picture;
        try {
            check(copied, "Windows didn't give a picture of the screen");
            picture = encoded(bitmap);
        } catch (...) {
            DeleteObject(bitmap);
            throw;
        }
        DeleteObject(bitmap);
        return {{"ok",true},{"picture",picture},{"width",width},{"height",height},{"whole",{int(monitor.width() * scale), int(monitor.height() * scale)}},{"screens",monitors().size()},{"windows",windows(monitor)}};
    }

    std::string describe(const json &request) {
        std::string text;
        for (const auto &action : request.at("actions")) {
            if (!text.empty()) text += ", ";
            if (action.contains("click")) text += "clicked at " + action.at("click").dump();
            else if (action.contains("move")) text += "moved the mouse";
            else if (action.contains("drag")) text += "dragged " + action.at("drag").dump();
            else if (action.contains("scroll")) text += "scrolled";
            else if (action.contains("type")) text += "typed " + std::to_string(wide(action.at("type").get<std::string>()).size()) + " characters";
            else if (action.contains("keys")) text += "pressed " + action.at("keys").get<std::string>();
            else if (action.contains("window")) text += "switched to " + action.at("window").get<std::string>();
            else text += "waited";
        }
        return text;
    }

    void control(const json &request) {
        const auto monitor = chosen(request);
        const auto move = [&](const json &at, size_t first = 0) {
            const auto point = at.get<std::vector<double>>();
            check(point.size() >= first + 2, "A position is x and y");
            const int x = int(monitor.area.left + point[first] / monitor.scale()), y = int(monitor.area.top + point[first + 1] / monitor.scale());
            const POINT place{x, y};
            check(PtInRect(&monitor.area, place), "This position is outside the screen");
            check(SetCursorPos(x, y), "Windows didn't accept the input");
            Sleep(30);
        };
        for (const auto &action : request.at("actions")) {
            needDesktop();
            const auto button = action.value("button", std::string{"left"});
            const DWORD down = button == "right" ? MOUSEEVENTF_RIGHTDOWN : button == "middle" ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_LEFTDOWN;
            const auto allowed = [](HWND window) {
                check(!stronger(window), "This window belongs to a program with administrator rights, and Windows lets no normal program control it. Use a command instead");
            };
            if (action.contains("click")) {
                move(action.at("click"));
                POINT point;
                GetCursorPos(&point);
                allowed(WindowFromPoint(point));
                for (int i = 0; i < std::clamp(action.value("count", 1), 1, 3); ++i) {
                    mouse(down);
                    Sleep(30);
                    mouse(down << 1);
                    Sleep(50);
                }
            } else if (action.contains("move")) move(action.at("move"));
            else if (action.contains("drag")) {
                const auto &line = action.at("drag");
                check(line.size() == 4, "A drag is x, y, and the x and y where it ends");
                move(line);
                mouse(down);
                const struct Release { DWORD up; ~Release() { try { mouse(up); } catch (const std::exception &) {} } } release{down << 1};
                for (int i = 1; i <= 10; ++i) {
                    const auto part = [&](size_t n) { return line[n].get<double>() + (line[n + 2].get<double>() - line[n].get<double>()) * i / 10; };
                    move(json{part(0), part(1)});
                }
            } else if (action.contains("scroll")) {
                if (action.contains("at")) move(action.at("at"));
                mouse(MOUSEEVENTF_WHEEL, action.at("scroll").get<int>() * WHEEL_DELTA);
            } else if (action.contains("window")) activate(action.at("window"));
            else if (action.contains("type") || action.contains("keys")) {
                allowed(GetForegroundWindow());
                if (action.contains("type")) type(action.at("type"));
                else press(action.at("keys"));
            } else Sleep(DWORD(std::clamp(action.at("wait").get<int>(), 0, 10000)));
            Sleep(50);
        }
    }

    // The user's own Explorer opens it. So it belongs to nobody who ends with the agent.
    void open(const std::wstring &target, const std::wstring &arguments) {
        ComPtr<IShellWindows> windows;
        ComPtr<IDispatch> desktop, background, application;
        ComPtr<IServiceProvider> services;
        ComPtr<IShellBrowser> browser;
        ComPtr<IShellView> view;
        ComPtr<IShellFolderViewDual> folder;
        ComPtr<IShellDispatch2> shell;
        VARIANT place{}, none{};
        place.vt = VT_I4;
        place.lVal = CSIDL_DESKTOP;
        long handle = 0;
        check(SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))) &&
              windows->FindWindowSW(&place, &none, SWC_DESKTOP, &handle, SWFO_NEEDDISPATCH, &desktop) == S_OK && SUCCEEDED(desktop.As(&services)) &&
              SUCCEEDED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) && SUCCEEDED(browser->QueryActiveShellView(&view)) &&
              SUCCEEDED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) && SUCCEEDED(background.As(&folder)) &&
              SUCCEEDED(folder->get_Application(&application)) && SUCCEEDED(application.As(&shell)), "The desktop of this PC isn't ready");
        const auto file = SysAllocString(target.c_str());
        VARIANT extra{};
        extra.vt = VT_BSTR;
        extra.bstrVal = SysAllocString(arguments.c_str());
        const auto result = shell->ShellExecute(file, extra, none, none, none);
        SysFreeString(file);
        VariantClear(&extra);
        check(SUCCEEDED(result), "Windows can't open this");
    }
}
