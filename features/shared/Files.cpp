#include "Files.h"
#include <set>
#include <vector>

namespace fs = std::filesystem;
using nlohmann::json;
using Handle = chubby::LocalHandle;

namespace files {
    namespace {
        constexpr uint64_t small = 1024 * 1024;  // Sent without asking first how much of it is already there.

        // Without this prefix Windows refuses long paths.
        fs::path longPath(const fs::path &path) {
            const auto full = fs::absolute(path).lexically_normal().wstring();
            if (full.starts_with(L"\\\\?\\")) return full;
            return full.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + full.substr(2) : L"\\\\?\\" + full;
        }

        Handle open(const fs::path &file, DWORD access, DWORD share, DWORD creation) {
            Handle handle(CreateFileW(file.c_str(), access, share, nullptr, creation, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
            if (handle.get() == INVALID_HANDLE_VALUE) (void)handle.release();
            return handle;
        }

        struct Summary {
            uint64_t files = 0, bytes = 0;
            json skipped = json::array();
            void skip(const std::string &name, const std::string &reason) {
                if (skipped.size() < 100) skipped.push_back({{"path",name},{"reason",reason}});
            }
            json text() const { return {{"files",files},{"bytes",bytes},{"skipped",skipped}}; }
        };

        // Symbolic links and junctions, but not the placeholders of OneDrive.
        bool link(const fs::path &path) {
            WIN32_FIND_DATAW data{};
            const auto search = FindFirstFileW(path.c_str(), &data);
            if (search != INVALID_HANDLE_VALUE) FindClose(search);
            return (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(data.dwReserved0);
        }

        // Only what was asked for, and nothing through a link that is already there.
        fs::path inside(const fs::path &folder, const std::string &expected, const std::string &name) {
            if (name != expected && !name.starts_with(expected + "/")) throw std::runtime_error("The other PC sent something else: " + name);
            if (!usable(name)) throw std::runtime_error("Windows can't use the name " + name);
            auto result = folder;
            for (const auto &part : fs::path(wide(name))) if (link(result /= part)) throw std::runtime_error("There is a link in the way");
            return result;
        }

        // The next line, unless the other PC says that it can't go on.
        json hear(Talk &talk) {
            auto line = talk.hear();
            if (line.contains("error")) throw std::runtime_error(line.at("error").get<std::string>());
            return line;
        }

        void sendFile(Talk &talk, const fs::path &file, const std::string &name, const std::function<void(uint64_t)> &advanced) {
            auto source = open(file, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING);
            // A program is still writing it, such as a log.
            if (!source) source = open(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, OPEN_EXISTING);
            LARGE_INTEGER size{};
            FILETIME time{};
            if (!source || !GetFileSizeEx(source.get(), &size) || !GetFileTime(source.get(), nullptr, nullptr, &time))
                return talk.say({{"skipped",name},{"reason",windowsError()}});
            const auto total = uint64_t(size.QuadPart);
            talk.say({{"path",name},{"size",total},{"time",uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime}});
            uint64_t at = 0;
            if (total >= small) {
                const auto answer = hear(talk);
                if (answer.contains("skip")) return;
                at = answer.at("from").get<uint64_t>();
            }
            LARGE_INTEGER position;
            position.QuadPart = LONGLONG(at);
            if (at > total || !SetFilePointerEx(source.get(), position, nullptr, FILE_BEGIN)) throw std::runtime_error("Cannot continue " + name);
            std::vector<char> bytes(256 * 1024);
            if (at && advanced) advanced(at);
            talk.between = false;
            while (at < total) {
                DWORD count = 0;
                const auto wanted = DWORD(std::min<uint64_t>(bytes.size(), total - at));
                if (!ReadFile(source.get(), bytes.data(), wanted, &count, nullptr)) throw std::runtime_error("Cannot read " + name + ": " + windowsError());
                if (!count) throw std::runtime_error(name + " got shorter while it was copied");
                talk.give({bytes.data(), count});
                at += count;
                if (advanced) advanced(count);
            }
            talk.between = true;
        }

        // Takes exactly the rest of this file from the conversation, whatever happens to it here. What is there of a large
        // file stays for the next time, also if something went wrong.
        void receiveFile(Talk &talk, const fs::path &target, std::string problem, const json &entry, Summary &sum, uint64_t spare) {
            const auto total = entry.at("size").get<uint64_t>(), time = entry.at("time").get<uint64_t>();
            const auto name = entry.at("path").get<std::string>();
            const FILETIME stamp{DWORD(time), DWORD(time >> 32)};
            const bool asks = total >= small;
            WIN32_FILE_ATTRIBUTE_DATA there{};
            if (asks && problem.empty() && GetFileAttributesExW(target.c_str(), GetFileExInfoStandard, &there) &&
                (uint64_t(there.nFileSizeHigh) << 32 | there.nFileSizeLow) == total && !CompareFileTime(&there.ftLastWriteTime, &stamp)) {
                talk.say({{"from",total}});
                ++sum.files;
                return;
            }
            // Its name says which version of the source it belongs to.
            auto part = target;
            part += L"." + std::to_wstring(total) + L"-" + std::to_wstring(time) + L".chubbypart";
            Handle file;
            if (problem.empty() && !(file = open(part, GENERIC_WRITE, 0, asks ? OPEN_ALWAYS : CREATE_ALWAYS))) problem = windowsError();
            LARGE_INTEGER start{}, none{};
            if (file && asks && (!SetFilePointerEx(file.get(), none, &start, FILE_END) || uint64_t(start.QuadPart) > total)) {
                start = {};
                if (!SetFilePointerEx(file.get(), none, nullptr, FILE_BEGIN) || !SetEndOfFile(file.get())) {
                    problem = windowsError();
                    file.reset();
                }
            }
            if (asks) {
                talk.say(file ? json{{"from",start.QuadPart}} : json{{"skip",true}});
                if (!file) return sum.skip(name, problem);
            }
            std::vector<char> bytes(256 * 1024);
            for (auto left = total - uint64_t(start.QuadPart); left;) {
                const auto count = talk.take(bytes.data(), size_t(std::min<uint64_t>(bytes.size(), left)));
                left -= count;
                // Someone else can be filling it at the same time.
                if (spare && !fits(target.parent_path(), count, spare)) throw std::runtime_error("The drive is full");
                DWORD written = 0;
                if (!problem.empty() || (WriteFile(file.get(), bytes.data(), DWORD(count), &written, nullptr) && written == count)) continue;
                problem = windowsError();
                // Nobody should wait for the rest of a large file that can't be kept.
                if (asks) throw std::runtime_error("Cannot write " + name + ": " + problem);
            }
            if (problem.empty() && !SetFileTime(file.get(), nullptr, nullptr, &stamp)) problem = windowsError();
            if (!file) return sum.skip(name, problem);
            file.reset();
            if (problem.empty() && !MoveFileExW(part.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) problem = windowsError();
            if (!problem.empty()) {
                if (!asks) DeleteFileW(part.c_str());
                return sum.skip(name, problem);
            }
            ++sum.files;
            sum.bytes += total - uint64_t(start.QuadPart);
        }
    }

    fs::path folderFor(const fs::path &folder) {
        const auto root = longPath(folder);
        std::error_code error;
        if (!fs::create_directories(root, error) && !fs::is_directory(root)) throw std::runtime_error("Cannot create the folder " + narrow(folder.wstring()) + ": " + error.message());
        return root;
    }

    bool fits(const fs::path &folder, uint64_t size, uint64_t spare) {
        std::error_code error;
        const auto free = fs::space(folder, error).available;
        return !error && free >= spare && free - spare >= size;
    }

    std::string windowsError() {
        char message[256];
        const auto size = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, GetLastError(),
                                         MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), message, sizeof(message), nullptr);
        std::string text(message, size);
        while (!text.empty() && isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
        return text.empty() ? "Error " + std::to_string(GetLastError()) : text;
    }

    bool usable(const std::string &name) {
        for (size_t start = 0; start <= name.size();) {
            const auto end = std::min(name.find('/', start), name.size());
            const auto part = std::string_view(name).substr(start, end - start);
            auto stem = std::string(part.substr(0, part.find('.')));
            std::ranges::transform(stem, stem.begin(), [](unsigned char c) { return char(toupper(c)); });
            const bool device = stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
                (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && isdigit(static_cast<unsigned char>(stem[3])));
            // Characters that turn the writing direction around can make "exe.jpg" out of "gpj.exe".
            const auto letters = wide(std::string(part));
            const bool turned = std::ranges::any_of(letters, [](wchar_t c) { return (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069); });
            if (part.empty() || device || turned || part.back() == '.' || part.back() == ' ' ||
                part.find_first_of("\\:*?\"<>|") != part.npos || std::ranges::any_of(part, [](unsigned char c) { return c < 32; })) return false;
            start = end + 1;
        }
        return true;
    }

    std::string name(const fs::path &source) {
        const auto full = longPath(source);
        const auto name = narrow((full.has_filename() ? full : full.parent_path()).filename().wstring());
        return name.ends_with(':') ? "" : name;  // A whole drive has none.
    }

    void walk(const fs::path &source, const std::function<void(const Found &)> &visit) {
        const auto root = longPath(source);
        const auto title = name(source);
        const auto kind = GetFileAttributesW(root.c_str());
        if (kind == INVALID_FILE_ATTRIBUTES || title.empty()) throw std::runtime_error("There is no file or folder " + narrow(source.wstring()));
        const bool folder = kind & FILE_ATTRIBUTE_DIRECTORY;
        visit({root, title, "", folder});
        if (!folder) return;
        std::error_code error;
        // Links could lead in circles or out of the folder.
        for (fs::recursive_directory_iterator item(root, fs::directory_options::skip_permission_denied, error), end; !error && item != end; item.increment(error)) {
            Found found{item->path(), narrow((fs::path(wide(title)) / item->path().lexically_relative(root)).wstring())};
            std::ranges::replace(found.name, '\\', '/');
            const auto type = GetFileAttributesW(found.path.c_str());
            found.folder = type != INVALID_FILE_ATTRIBUTES && (type & FILE_ATTRIBUTE_DIRECTORY);
            std::error_code closed;
            if (link(found.path)) {
                item.disable_recursion_pending();
                found.problem = "A link";
            } else if (found.folder && (fs::directory_iterator(found.path, closed), closed)) found.problem = closed.message();
            visit(found);
        }
        if (error) throw std::runtime_error("Cannot read the folder: " + error.message());
    }

    json send(Talk &talk, const fs::path &source, const std::function<void(uint64_t)> &advanced) try {
        walk(source, [&](const Found &found) {
            if (!found.problem.empty()) talk.say({{"skipped",found.name},{"reason",found.problem}});
            else if (found.folder) talk.say({{"path",found.name}});
            else sendFile(talk, found.path, found.name, advanced);
        });
        talk.say({{"end",true}});
        return hear(talk);
    } catch (const Talk::Gone &) {
        // It may have said why before it left.
        hear(talk);
        throw;
    }

    json receive(Talk &talk, const fs::path &folder, const std::string &expected, uint64_t limit, uint64_t spare) {
        const auto root = folderFor(folder);
        Summary sum;
        const auto before = [](const fs::path &a, const fs::path &b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; };
        std::set<fs::path, decltype(before)> named(before);
        size_t entries = 0;
        for (json entry; !(entry = hear(talk)).contains("end");) {
            // Empty files and folders take space, too.
            if (spare && (++entries > 100'000 || !fits(root, 0, spare))) throw std::runtime_error("The drive is full");
            if (entry.contains("skipped")) {
                sum.skip(entry.at("skipped"), entry.at("reason"));
                continue;
            }
            const auto name = entry.at("path").get<std::string>();
            fs::path target;
            std::string problem;
            try { target = inside(root, expected, name); }
            catch (const std::exception &error) { problem = error.what(); }
            named.insert(target);
            if (const auto size = entry.value("size", uint64_t{}); size > limit) throw std::runtime_error("It is too large");
            else limit -= size;
            if (entry.contains("size")) receiveFile(talk, target, problem, entry, sum, spare);
            else {
                std::error_code error;
                if (problem.empty() && !fs::create_directory(target, error) && !fs::is_directory(target)) problem = "A file has this name";
                if (!problem.empty()) sum.skip(name, problem);
            }
        }
        if (spare) {
            // What an earlier try left there and the sender has renamed or changed since.
            std::vector<fs::path> old;
            for (const auto &item : fs::recursive_directory_iterator(root)) if (!named.contains(item.path())) old.push_back(item.path());
            std::error_code error;
            for (const auto &path : old) fs::remove_all(path, error);
        }
        talk.say(sum.text());
        return sum.text();
    }
}
