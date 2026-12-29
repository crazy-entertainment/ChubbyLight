#include "Agents.h"
#include "Files.h"
#include "Screen.h"
#include "Tasks.h"
#include <objbase.h>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>

namespace fs = std::filesystem;
using nlohmann::json;

namespace agents {
    namespace {
        std::mutex telling;
        std::condition_variable noting;
        int told = 0, noted = 0;
        std::atomic<ULONGLONG> used;

        void tell(const json &line) {
            std::cout << line.dump(-1, ' ', false, json::error_handler_t::replace) << std::endl;
            if (!std::cout) ExitProcess(0);
        }

        // The service writes down what happens here, and only then it happens.
        void did(const json &request, std::string text) {
            text = request.value("agent", std::string{"An agent"}).substr(0, 60) + " " + text;
            if (text.size() > 2000) text = text.substr(0, 2000) + " … (" + std::to_string(text.size() - 2000) + " more)";
            std::unique_lock lock(telling);
            // Keep the full audit entry separate from the short, optional notification.
            const auto summary = request.find("summary");
            tell({{"did",text},{"action",request.at("do")},
                  {"summary",summary != request.end() && summary->is_string() && summary->get_ref<const std::string &>().size() <= 288 ? *summary : ""}});
            const int mine = ++told;
            if (!noting.wait_for(lock, std::chrono::seconds(15), [&] { return noted >= mine; })) throw std::runtime_error("The service of this PC doesn't answer");
        }

        // A text file and how it says which alphabet it uses. PowerShell 5.1 writes UTF-16 by itself.
        struct Text {
            std::string words;
            std::string_view mark;
        };
        constexpr std::string_view utf8 = "\xEF\xBB\xBF", utf16 = "\xFF\xFE";

        Text read(const fs::path &file) {
            std::ifstream in(file, std::ios::binary);
            if (!in) throw std::runtime_error("Cannot open " + narrow(file.wstring()));
            if (fs::file_size(file) > 64 * 1024 * 1024) throw std::runtime_error("This file is too large for a text. Fetch it instead");
            std::string bytes(std::istreambuf_iterator<char>(in), {});
            if (bytes.starts_with(utf16)) return {narrow({reinterpret_cast<const wchar_t *>(bytes.data()) + 1, bytes.size() / 2 - 1}), utf16};
            if (bytes.starts_with(utf8)) return {bytes.substr(utf8.size()), utf8};
            if (bytes.find('\0') != bytes.npos) throw std::runtime_error("This isn't a text file. Fetch it instead");
            return {bytes, {}};
        }

        void write(const fs::path &file, const Text &text, bool append = false) {
            if (file.has_parent_path()) fs::create_directories(file.parent_path());
            // A new one takes its place once it is complete. This program can end at any moment, and disks get full.
            auto part = append ? file : fs::weakly_canonical(file);
            const auto target = part;
            if (!append) part += L"." + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".chubbypart";
            std::ofstream out(part, append ? std::ios::binary | std::ios::app : std::ios::binary);
            if (!append) out << text.mark;
            if (text.mark == utf16) {
                const auto words = wide(text.words);
                out.write(reinterpret_cast<const char *>(words.data()), std::streamsize(words.size() * sizeof(wchar_t)));
            } else out << text.words;
            const bool good = bool(out.flush());
            out.close();
            // It keeps the rights and the date of creation of the old one. Windows can take that away and then fail.
            if (good && (append || (fs::exists(target) && ReplaceFileW(target.c_str(), part.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) ||
                         (!fs::exists(target) && MoveFileExW(part.c_str(), target.c_str(), 0)))) return;
            if (!append) DeleteFileW(part.c_str());
            throw std::runtime_error("Cannot write " + narrow(file.wstring()));
        }

        json readLines(const json &request) {
            const auto text = read(wide(request.at("path"))).words;
            const auto first = std::max(1, request.value("line", 1)), count = std::clamp(request.value("lines", 1000), 1, 5000);
            std::string part;
            int line = 1, last = 0;
            bool cut = false;
            for (size_t start = 0; start < text.size(); ++line) {
                const auto end = std::min(text.find('\n', start), text.size() - 1) + 1;
                if (line >= first && line < first + count && !cut) {
                    cut = part.size() + end - start > 50000;
                    if (!cut) part.append(text, start, end - start), last = line;
                    else if (part.empty()) throw std::runtime_error("This line is too long to read. Fetch the file instead");
                }
                start = end;
            }
            return {{"ok",true},{"text",part},{"first",first},{"last",last},{"total",line - 1}};
        }

        json edit(const json &request) {
            const fs::path file = wide(request.at("path"));
            auto content = read(file);
            auto &text = content.words;
            const auto before = request.at("old").get<std::string>(), after = request.at("new").get<std::string>();
            if (before.empty()) throw std::runtime_error("The old text is empty");
            // Agents write \n. Keep the line ends that the file has.
            const auto fitting = [&](std::string part) {
                if (text.find("\r\n") == text.npos || part.find('\r') != part.npos) return part;
                for (size_t at = 0; (at = part.find('\n', at)) != part.npos; at += 2) part.insert(at, 1, '\r');
                return part;
            };
            const auto old = fitting(before), next = fitting(after);
            int found = 0;
            for (size_t at = 0; (at = text.find(old, at)) != text.npos; at += old.size()) ++found;
            if (!found) throw std::runtime_error("The old text isn't in this file");
            if (found > 1 && !request.value("all", false)) throw std::runtime_error("The old text is in this file " + std::to_string(found) + " times. Give more of it, or replace all");
            for (size_t at = 0; (at = text.find(old, at)) != text.npos; at += next.size()) text.replace(at, old.size(), next);
            write(file, content);
            return {{"ok",true},{"replaced",found}};
        }

        json describe() {
            wchar_t name[256];
            DWORD size = DWORD(std::size(name));
            GetUserNameW(name, &size);
            const auto folder = narrow(_wgetenv(L"USERPROFILE"));
            return {{"ok",true},{"user",narrow(name)},{"folder",folder},{"screens",GetSystemMetrics(SM_CMONITORS)}};
        }

        json act(Talk &talk, Tasks &tasks, const json &request) {
            const auto what = request.at("do").get<std::string>();
            const auto path = request.value("path", std::string{});
            const auto did = [&](const std::string &text) { agents::did(request, text); };
            if (what == "hello") return describe();
            if (what == "run") {
                did("ran: " + request.at("command").get<std::string>());
                return tasks.run(request);
            }
            if (what == "task") {
                if (!request.contains("id")) return tasks.list();
                if (request.value("stop", false)) did("stopped its task " + request.at("id").dump());
                else if (request.contains("input")) did("wrote " + std::to_string(request.value("input", std::string{}).size()) + " characters to its task " + request.at("id").dump());
                return tasks.follow(request);
            }
            if (what == "open") {
                const auto arguments = request.value("arguments", std::string{});
                did("opened " + path + " " + arguments);
                const fs::path target = wide(path);
                if (target.is_absolute() && !fs::exists(target)) throw std::runtime_error("There is no " + path);
                screen::open(target.wstring(), wide(arguments));
                return {{"ok",true}};
            }
            if (what == "look") {
                did("looked at the screen");
                return screen::look(request);
            }
            if (what == "control") {
                did(screen::describe(request));
                screen::control(request);
                Sleep(300);
                return screen::look(request);
            }
            if (what == "read") {
                did("read " + path);
                return readLines(request);
            }
            if (what == "write") {
                did("wrote " + path);
                char first[2]{};
                const bool append = request.value("append", false);
                if (append) std::ifstream(wide(path), std::ios::binary).read(first, 2);
                write(wide(path), {request.at("text"), std::string_view(first, 2) == utf16 ? utf16 : ""}, append);
                return {{"ok",true}};
            }
            if (what == "edit") {
                did("changed " + path);
                return edit(request);
            }
            if (what == "send") {
                did("copied " + path + " to its PC");
                if (!fs::exists(wide(path))) throw std::runtime_error("There is no " + path);
                talk.say({{"ok",true}});
                files::send(talk, wide(path));
                return nullptr;
            }
            if (what == "receive") {
                did("copied " + request.at("name").get<std::string>() + " to " + path);
                files::folderFor(wide(path));
                talk.say({{"ok",true}});
                files::receive(talk, wide(path), request.at("name"));
                return nullptr;
            }
            throw std::runtime_error("This PC has another version of ChubbyLight and doesn't know this");
        }

        void serve(const std::string &channel, Tasks &tasks) {
            const auto started = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            try {
                auto pipe = chubby::LocalPipe::connect({channel.begin(), channel.end()});
                if (!pipe) return;
                Talk talk(std::move(pipe));
                const auto request = talk.hear();
                try {
                    if (const auto answer = act(talk, tasks, request); !answer.is_null()) talk.say(answer);
                } catch (const std::exception &error) { if (talk.between) talk.say({{"ok",false},{"error",error.what()}}); }
            } catch (const std::exception &) { /* The other PC has left. */ }
            if (SUCCEEDED(started)) CoUninitialize();
        }

        // Everything an agent started belongs to the job this program is in, and so does the program of our console.
        DWORD programs() {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION job{};
            QueryInformationJobObject(nullptr, JobObjectBasicAccountingInformation, &job, sizeof(job), nullptr);
            return job.ActiveProcesses;
        }
    }

    int guest() {
        if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE) return 1;
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        // An update must be able to replace the program folder.
        if (const auto home = _wgetenv(L"USERPROFILE")) SetCurrentDirectoryW(home);
        // The commands share its hidden console. Windows programs print in the alphabet that their console has when they start.
        SetConsoleCP(CP_UTF8);
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCtrlHandler([](DWORD) -> BOOL { return TRUE; }, TRUE);
        // What an agent starts gets none of these.
        for (const auto id : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) SetHandleInformation(GetStdHandle(id), HANDLE_FLAG_INHERIT, 0);
        static const auto alone = programs();
        static Tasks tasks([](const json &titles) {
            used = GetTickCount64();
            std::lock_guard lock(telling);
            tell({{"tasks",titles}});
        });
        static std::atomic<int> open = 0;
        used = GetTickCount64();
        std::thread([] {
            for (;; Sleep(10000)) if (!open && GetTickCount64() - used > 600000 && programs() <= alone) ExitProcess(0);
        }).detach();
        for (std::string line; std::getline(std::cin, line);) {
            const auto order = json::parse(line);
            if (order.contains("noted")) {
                std::lock_guard lock(telling);
                ++noted;
                noting.notify_all();
                continue;
            }
            const auto channel = order.at("channel").get<std::string>();
            ++open;
            std::thread([channel] {
                serve(channel, tasks);
                used = GetTickCount64();
                --open;
            }).detach();
        }
        ExitProcess(0);
    }
}
