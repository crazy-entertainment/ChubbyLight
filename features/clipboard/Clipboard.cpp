#include "Clipboard.h"
#include "Text.h"
#include <ole2.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <stdexcept>

using nlohmann::json;

namespace clipboard {
    // Each side runs as the signed-in user. Read the same choice for live streams and outstanding file offers.
    static std::wstring settings() {
        const auto test = _wgetenv(L"CHUBBY_INSTALLATION");
        return test ? std::wstring(L"Software\\ChubbyLight\\Tests\\") + test : L"Software\\ChubbyLight";
    }

    Mode mode() {
        DWORD value = 0, size = sizeof(value);
        const auto error = RegGetValueW(HKEY_CURRENT_USER, settings().c_str(), L"Clipboard", RRF_RT_REG_DWORD, nullptr, &value, &size);
        if (error == ERROR_FILE_NOT_FOUND) return Mode::everything;
        return error || value > DWORD(Mode::text) ? Mode::text : Mode(value);
    }

    bool setMode(Mode choice) {
        return choice <= Mode::text && !RegSetKeyValueW(HKEY_CURRENT_USER, settings().c_str(), L"Clipboard", REG_DWORD, &choice, sizeof(choice));
    }

    namespace {
        constexpr size_t most = 128 * 1024 * 1024;
        std::string self;
        std::function<void()> tell;
        HWND window;

        // The same for every program on this PC until Windows starts again.
        const auto start_of_windows = std::to_string((std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() -
                                                      int64_t(GetTickCount64() / 1000)) / 60);

        // History and cloud exclusions travel with the text. HTML and RTF can embed pictures.
        std::vector<std::pair<std::string, UINT>> known(Mode choice) {
            std::vector<std::pair<std::string, UINT>> all = {{"text",CF_UNICODETEXT}};
            for (const auto name : {L"ExcludeClipboardContentFromMonitorProcessing", L"CanIncludeInClipboardHistory", L"CanUploadToCloudClipboard"})
                all.emplace_back(narrow(name), RegisterClipboardFormatW(name));
            if (choice != Mode::text) {
                for (const auto name : {L"HTML Format", L"Rich Text Format", L"PNG"})
                    all.emplace_back(narrow(name), RegisterClipboardFormatW(name));
                all.emplace_back("picture", CF_DIB);
            }
            return all;
        }

        bool payload(const std::string &name) {
            return name == "text" || name == "HTML Format" || name == "Rich Text Format" || name == "PNG" || name == "picture";
        }

        struct Open {
            // Another program may be using it right now.
            Open() {
                for (int i = 0; i < 50; ++i, Sleep(20)) if (OpenClipboard(window)) return;
                throw std::runtime_error("Another program keeps the clipboard");
            }
            ~Open() { CloseClipboard(); }
        };

        std::string content(UINT format) {
            const auto handle = GetClipboardData(format);
            const auto size = handle ? GlobalSize(handle) : 0;
            const auto data = size && size <= most ? static_cast<const char *>(GlobalLock(handle)) : nullptr;
            if (!data) return {};
            std::string bytes(data, size);
            GlobalUnlock(handle);
            return bytes;
        }

        // Whether this very program put it there.
        bool ours() {
            DWORD process = 0;
            GetWindowThreadProcessId(GetClipboardOwner(), &process);
            return process == GetCurrentProcessId();
        }

        LRESULT CALLBACK procedure(HWND handle, UINT message, WPARAM a, LPARAM b) {
            if (message != WM_CLIPBOARDUPDATE) return DefWindowProcW(handle, message, a, b);
            if (!ours()) tell();
            return 0;
        }
    }

    UINT mark() {
        static const auto format = RegisterClipboardFormatW(L"ChubbyLight.Copy");
        return format;
    }

    void start(std::function<void()> changed) {
        tell = std::move(changed);
        OleInitialize(nullptr);
        WNDCLASSW type{};
        type.lpfnWndProc = procedure;
        type.lpszClassName = L"ChubbyLight.Clipboard";
        RegisterClassW(&type);
        window = CreateWindowW(type.lpszClassName, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        if (!window || !AddClipboardFormatListener(window)) throw std::runtime_error("Cannot follow the clipboard");
    }

    void belongs_to(const std::string &pc) { self = pc; }

    std::optional<Copy> take() {
        Copy copy;
        const auto choice = mode();
        const auto has = [](UINT format) { return IsClipboardFormatAvailable(format) != FALSE; };
        // A mail program also offers its mails as files, but whoever copies a text or picture wants that.
        copy.handed = has(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW)) && !has(CF_HDROP) && (has(mark()) || (!has(CF_UNICODETEXT) && !has(CF_DIB)));
        const Open open;
        if (choice != Mode::everything && (copy.handed || has(CF_HDROP))) return {};
        copy.id = content(mark()).c_str();
        if (copy.id.empty()) copy.id = self + "." + start_of_windows + "." + std::to_string(GetClipboardSequenceNumber());
        if (copy.handed) return copy;
        if (const auto dropped = static_cast<HDROP>(GetClipboardData(CF_HDROP))) {
            for (UINT i = 0; i < DragQueryFileW(dropped, 0xFFFFFFFF, nullptr, 0); ++i) {
                std::wstring path(DragQueryFileW(dropped, i, nullptr, 0) + 1, L'\0');
                path.resize(DragQueryFileW(dropped, i, path.data(), UINT(path.size())));
                copy.files.push_back(path);
            }
            return copy;
        }
        bool included = false;
        for (const auto &[name, format] : known(choice)) {
            const auto bytes = has(format) ? content(format) : "";
            if (bytes.empty() || copy.data.size() + bytes.size() > most) continue;
            copy.formats.push_back({name, bytes.size()});
            included |= payload(name);
            copy.data += bytes;
        }
        if (!included) return {};
        return copy;
    }

    bool empty() { return !CountClipboardFormats(); }

    void clear(const std::string &id) {
        const Open open;
        // What someone copied here has no ID yet, and nobody else may clear it.
        if (!id.empty() && id == content(mark()).c_str()) EmptyClipboard();
    }

    bool put(const std::string &id, const json &formats, const std::string &data) {
        std::vector<std::pair<UINT, std::string>> parts;
        const auto usable = known(mode());
        bool included = false;
        size_t at = 0;
        for (const auto &entry : formats) {
            const auto name = entry.at(0).get<std::string>();
            const auto size = entry.at(1).get<size_t>();
            if (size > data.size() - at) throw std::runtime_error("The other PC sent something else");
            const auto found = std::ranges::find(usable, name, [](const auto &format) { return format.first; });
            // Programs read a text until its end, and trust that there is one.
            if (found != usable.end() && size) {
                parts.emplace_back(found->second, found->second == CF_DIB ? data.substr(at, size) : data.substr(at, size) + std::string(3, '\0'));
                included |= payload(name);
            }
            at += size;
        }
        if (!included) return false;
        parts.emplace_back(mark(), id + '\0');
        const Open open;
        EmptyClipboard();
        for (const auto &[format, bytes] : parts) {
            const auto handle = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
            if (!handle) continue;
            std::memcpy(GlobalLock(handle), bytes.data(), bytes.size());
            GlobalUnlock(handle);
            if (!SetClipboardData(format, handle)) GlobalFree(handle);
        }
        return true;
    }
}
