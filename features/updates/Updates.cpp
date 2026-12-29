// The feature "Hive updates": the other PCs of the Hive follow when one gets another version. The launcher runs this program to fetch the
// version that the Hive wants, and the service runs it as a guest for each PC that fetches ours. It decides nothing: whether a version is
// wanted and really from us is up to the service, see service/update.h.
#include "Door.h"
#include "Files.h"
#include "Guests.h"
#include <tlhelp32.h>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

using nlohmann::json;
namespace fs = std::filesystem;

namespace {
    constexpr auto feature = "Hive updates";
    constexpr auto package = "ChubbyLight.exe";

    void require(bool ok, const char *problem) {
        if (!ok) throw std::runtime_error(problem);
    }

    // The folder of this version. The one before it lies beside it.
    fs::path current() { return this_program().parent_path().parent_path(); }

    // What Runner.exe of a version says until it ends. It can end with "expected" instead of 0.
    std::string run(const fs::path &version, const std::wstring &arguments, DWORD expected = 0) {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE read = nullptr, write = nullptr;
        require(CreatePipe(&read, &write, &inherit, 0), "No pipe");
        chubby::LocalHandle reader(read), writer(write);
        SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW start{sizeof(start)};
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdOutput = write;
        PROCESS_INFORMATION child{};
        const auto program = version / "Runner.exe";
        auto command = L"\"" + program.wstring() + L"\" " + arguments;
        require(CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &child), "This version can't be read");
        chubby::LocalHandle process(child.hProcess), thread(child.hThread);
        writer.reset();
        // It reads files that can be on a slow disk, but it always ends.
        const std::jthread patience([&process](std::stop_token stop) {
            std::mutex mutex;
            std::unique_lock lock(mutex);
            std::condition_variable_any().wait_for(lock, stop, std::chrono::minutes(10), [] { return false; });
            if (!stop.stop_requested()) TerminateProcess(process.get(), 1);
        });
        std::string said;
        char buffer[4096];
        for (DWORD count = 0; ReadFile(read, buffer, sizeof(buffer), &count, nullptr) && count;) said.append(buffer, count);
        DWORD code = 1;
        WaitForSingleObject(process.get(), INFINITE);
        require(GetExitCodeProcess(process.get(), &code) && (!code || code == expected), "This version is damaged");
        return said;
    }

    // How Runner.exe names a version in its first line.
    json read(const std::string &said) {
        std::istringstream words(said);
        char mark = 0;
        std::string list;
        unsigned features = 0;
        uint64_t built = 0;
        require(bool(words >> mark >> list >> features >> built) && mark == '=', "This is no version");
        json version = {{"list",list},{"features",features},{"built",built}};
        // Everything it has to offer, in the next line. A version from before Host and Viewer could be left out doesn't say so.
        unsigned offered = 0;
        if (words >> mark >> offered && mark == '~') version["offered"] = offered;
        return version;
    }

    // Null if there is none, or one from before this feature.
    json versionIn(const fs::path &folder) try { return read(run(folder, L"--check-features")); }
    catch (const std::exception &) { return nullptr; }

    // When it was built is only told, and part of the list anyway.
    bool same(const json &a, const json &b) { return a.is_object() && b.is_object() && a.at("list") == b.at("list") && a.at("features") == b.at("features"); }
    // Whether these features of this version can be taken from there.
    bool holds(const json &there, const json &wanted) {
        return there.is_object() && there.at("list") == wanted.at("list") && !(wanted.at("features").get<unsigned>() & ~there.at("features").get<unsigned>());
    }

    // Whether a file really is that version, and from us. The service checks it once more, where nobody can change it.
    bool genuine(const fs::path &file, const json &wanted) try {
        return same(read(run(current(), L"--verify " + std::to_wstring(wanted.at("features").get<unsigned>()) + L" \"" + file.wstring() + L"\"")), wanted);
    } catch (const std::exception &) { return false; }

    fs::path folderOnThisPc() { return place(FOLDERID_LocalAppData) / installation() / "Update"; }

    // Puts these features of a version that this PC has into one file, without an invitation. False if it doesn't have them.
    bool pack(const json &wanted, const fs::path &file) {
        for (const auto &folder : {current(), current().parent_path() / "previous"}) try {
            const auto version = versionIn(folder);
            if (!holds(version, wanted)) continue;
            run(folder, L"--repack " + std::to_wstring(wanted.at("features").get<unsigned>()) + L" \"" + file.wstring() + L"\"");
            // It is the same file each time, down to its date. So a copy that broke off can go on.
            fs::last_write_time(file, std::chrono::clock_cast<std::chrono::file_clock>(std::chrono::sys_seconds(std::chrono::seconds(version.at("built").get<int64_t>()))));
            return true;
        } catch (const std::exception &) { /* Something in it is damaged. Another PC may have a good one. */ }
        return false;
    }

    // --- Another PC fetches a version from here

    // One at a time for each PC, so it can't fill the disk here.
    void give(Talk talk, const std::string &peer) {
        const auto wanted = talk.hear(30000).at("version");
        static std::mutex turn;
        const std::unique_lock mine(turn, std::try_to_lock);
        if (!mine) return talk.say({{"ready",false}});
        const auto folder = folderOnThisPc() / ("out-" + peer.substr(0, 16));
        const struct Clean {
            const fs::path &folder;
            Clean(const fs::path &place) : folder(place) { clean(); }  // Something may have ended the last time.
            ~Clean() { clean(); }
            void clean() { std::error_code error; fs::remove_all(folder, error); }
        } clean(folder);
        const bool there = pack(wanted, files::folderFor(folder) / package);
        talk.say({{"ready",there}});
        if (!there) return;
        std::cout << json{{"did","Took the version that runs here"}}.dump() << std::endl;
        files::send(talk, folder / package);
    }

    // --- This PC fetches the version that the Hive wants

    json ask(const std::wstring &service, const json &question) {
        Talk talk(knock(service, true));
        talk.say(question);
        return talk.hear();
    }

    // The other PC can be hijacked. Whatever it sends or doesn't send, this ends, and only what is in its own folder is lost.
    void fetch(const std::wstring &service, const json &wanted, const std::string &peer, const fs::path &folder) {
        Talk talk(knock(service, true));
        const std::jthread patience([&talk](std::stop_token stop) {
            std::mutex mutex;
            std::unique_lock lock(mutex);
            std::condition_variable_any().wait_for(lock, stop, std::chrono::minutes(30), [] { return false; });
            if (!stop.stop_requested()) talk.end();
        });
        talk.say({{"to",peer},{"feature",feature}});
        require(talk.hear(30000).at("ok") == true, "unreachable");
        talk.say({{"version",wanted}});
        require(talk.hear(180000).at("ready") == true, "unreachable");  // It packs it first.
        files::receive(talk, folder, package, 2'000'000'000);
    }

    bool running(const wchar_t *name) {
        const chubby::LocalHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        PROCESSENTRY32W entry{sizeof(entry)};
        for (BOOL more = Process32FirstW(snapshot.get(), &entry); more; more = Process32NextW(snapshot.get(), &entry))
            if (!_wcsicmp(entry.szExeFile, name)) return true;
        return false;
    }

    // The installation ends the launcher, but can't start it with the rights of the user. This program goes on meanwhile.
    void bringBack(const std::wstring &launcher) {
        const auto program = current().parent_path() / "current" / "client" / "ChubbyLight.exe";
        for (int i = 0; i < 40 && !running(L"ChubbyLight-update.exe"); ++i) Sleep(50);
        for (int i = 0; i < 1200 && running(L"ChubbyLight-update.exe"); ++i) Sleep(250);
        if (launcher.empty()) return;
        auto command = L"\"" + program.wstring() + L"\"" + (launcher == L"tray" ? L" --tray" : L"");
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, program.parent_path().c_str(), &start, &child)) return;
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }

    json follow(const json &order) {
        const auto service = installation();
        const chubby::LocalHandle turn(CreateMutexW(nullptr, FALSE, (L"Local\\ChubbyLight.Update." + service).c_str()));
        if (!turn || WaitForSingleObject(turn.get(), 0) == WAIT_TIMEOUT) return {{"failed","busy"}};
        const auto &wanted = order.at("fetch");
        // A copy that broke off goes on here. Others are of no use any more.
        const auto place = folderOnThisPc() / ("in-" + wanted.at("list").get<std::string>().substr(0, 16) + "-" + std::to_string(wanted.at("features").get<unsigned>()));
        std::error_code error;
        for (const auto &old : fs::directory_iterator(folderOnThisPc(), error))
            if (old.path() != place && old.path().filename().wstring().starts_with(L"in-")) fs::remove_all(old.path(), error);
        // One that arrived while someone streamed is still there. Otherwise this PC may have it, or others give it. Not everyone has every feature, so
        // it can come in parts.
        const auto mask = wanted.at("features").get<unsigned>();
        const auto whole = files::folderFor(place / "whole") / package;
        std::vector<fs::path> parts;
        for (const auto &path : order.value("files", std::vector<std::string>{})) parts.push_back(wide(path));
        for (const auto &source : fs::directory_iterator(place, error)) if (source.path().filename() != "whole" && fs::exists(source.path() / package, error)) parts.push_back(source.path() / package);
        constexpr auto base = 0x80000000u;  // What every PC has.
        unsigned missing = mask | base;
        const auto complete = [&] {
            if (genuine(whole, wanted)) return true;
            fs::remove(whole, error);
            auto arguments = L"--assemble " + std::to_wstring(mask) + L" " + wide(wanted.at("list").get<std::string>()) + L" \"" + whole.wstring() + L"\"";
            for (const auto &part : parts) arguments += L" \"" + part.wstring() + L"\"";
            try {
                const auto said = run(current(), arguments, 4);
                if (said.starts_with('-')) missing = std::stoul(said.substr(1));
            } catch (const std::exception &) { return false; }
            return genuine(whole, wanted);
        };
        const auto take = [&](const fs::path &folder, unsigned features, const auto &get) {
            const json part = {{"list",wanted.at("list")},{"features",features},{"built",wanted.at("built")}};
            try { get(part, files::folderFor(folder)); }
            catch (const std::exception &) { return; }
            if (genuine(folder / package, part)) parts.push_back(folder / package);
            else fs::remove_all(folder, error);
        };
        bool ready = complete();
        if (!ready) {
            for (const auto &[name, version] : {std::pair{"own", current()}, {"own-previous", current().parent_path() / "previous"}}) {
                fs::remove_all(place / name, error);
                const auto there = versionIn(version);
                if (there.is_object() && there.at("list") == wanted.at("list"))
                    take(place / name, there.at("features").get<unsigned>() & mask, [](const json &part, const fs::path &folder) { pack(part, folder / package); });
            }
            ready = complete();
        }
        for (const auto &peer : order.at("from")) {
            if (ready) break;
            const auto offer = peer.at("features").get<unsigned>() & mask;
            if (!((offer | base) & missing)) continue;
            const auto id = peer.at("id").get<std::string>();
            const auto source = place / id.substr(0, 16);
            // A good source only ever leaves one unfinished file.
            if (std::distance(fs::directory_iterator(source, error), fs::directory_iterator()) > 1) fs::remove_all(source, error);
            const auto before = parts.size();
            take(source, offer, [&](const json &part, const fs::path &folder) { fetch(service, part, id, folder); });
            if (parts.size() > before) ready = complete();
        }
        if (!ready) return {{"failed","unreachable"},{"missing",missing & ~base}};
        const auto &file = whole;
        const auto answer = ask(service, {{"install",narrow(file.wstring())}});
        const bool begun = answer.at("ok") == true;
        const auto reason = answer.value("reason", std::string{"invalid"});
        // Otherwise it stays for the next try, when nobody streams any more.
        if (begun || reason == "invalid") fs::remove_all(place, error);
        if (!begun) return {{"failed",reason}};
        bringBack(wide(order.value("launcher", std::string{})));
        return {{"done",true}};
    }
}

int wmain(int argc, wchar_t **argv) try {
    if (argc != 2) return 1;
    // Windows can't move a folder that a program works in.
    wchar_t system[MAX_PATH];
    if (!GetSystemDirectoryW(system, MAX_PATH) || !SetCurrentDirectoryW(system)) return 1;
    const std::wstring_view what = argv[1];
    if (what == L"--guest") {
        if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE) return 1;
        receive([](const json &) {}, give);
    }
    const auto answer = what == L"--show" ? json{{"previous",versionIn(current().parent_path() / "previous")}} : follow(json::parse(narrow(argv[1])));
    std::cout << answer.dump() << std::endl;
    return 0;
} catch (const std::exception &) { return 1; }
