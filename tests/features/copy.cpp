// Copy and paste between two PCs, each a window station with a clipboard of its own. The user's clipboard stays out of it.
// Only an administrator can create them. The test plays the services: it passes on what the two programs say, and can cut that.
#include "Door.h"
#include "Files.h"
#include "Talk.h"
#include <winsock2.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <psapi.h>
#include <wrl/client.h>
#include <cstdio>
#include <fstream>
#include <future>
#include <iostream>
#include <random>
#include <thread>

namespace fs = std::filesystem;
using nlohmann::json;
using Handle = chubby::LocalHandle;
using chubby::LocalPipe;
#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed: " #test); } while (0)

static void passed_so_far(const char *what) {
    static const auto start = GetTickCount64();
    std::printf("PASS %s (%llu s)\n", what, (GetTickCount64() - start) / 1000);
}

static std::string content(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// A program at one of the PCs that copies or pastes something. It runs on that PC's window station.
static int program(int argc, wchar_t **argv) {
    USEROBJECTFLAGS flags{};
    CHECK(GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof(flags), nullptr));
    CHECK(!(flags.dwFlags & WSF_VISIBLE));  // Check the child's actual station before even opening the clipboard.
    const std::wstring what = argv[2];
    OleInitialize(nullptr);
    const auto window = CreateWindowW(L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    const auto open = [&] { for (int i = 0; i < 100; ++i, Sleep(10)) if (OpenClipboard(window)) return; throw std::runtime_error("The clipboard is busy"); };
    const auto set = [](UINT format, const void *data, size_t size) {
        const auto handle = GlobalAlloc(GMEM_MOVEABLE, size);
        std::memcpy(GlobalLock(handle), data, size);
        GlobalUnlock(handle);
        CHECK(SetClipboardData(format, handle));
    };
    const auto get = [](UINT format) {
        const auto handle = GetClipboardData(format);
        if (!handle) return std::string();
        std::string data(static_cast<const char *>(GlobalLock(handle)), GlobalSize(handle));
        GlobalUnlock(handle);
        return data;
    };
    const auto html = RegisterClipboardFormatW(L"HTML Format"), png = RegisterClipboardFormatW(L"PNG"), secret = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    if (what == L"copy") {
        open();
        EmptyClipboard();
        const std::wstring text = argv[3];
        set(CF_UNICODETEXT, text.c_str(), (text.size() + 1) * 2);
        if (argc > 4) {
            set(html, "Version:0.9 <b>bold</b>", 24);
            const std::string picture(20'000'000, 'p');
            set(png, picture.data(), picture.size());
            set(secret, "\1\0\0", 4);
        }
        CloseClipboard();
    } else if (what == L"copy-long") {
        const std::wstring text(3'000'000, L'l');
        open();
        EmptyClipboard();
        set(CF_UNICODETEXT, text.c_str(), (text.size() + 1) * 2);
        CloseClipboard();
    } else if (what == L"copy-picture") {
        // As the key PrtScn does it. One row above the other, each of two pixels: red, green, blue, white.
        const DWORD colors[] = {0xff0000, 0x00ff00, 0x0000ff, 0xffffff};
        const auto bitmap = CreateBitmap(2, 2, 1, 32, colors);
        CHECK(bitmap);
        open();
        EmptyClipboard();
        CHECK(SetClipboardData(CF_BITMAP, bitmap));
        CloseClipboard();
    } else if (what == L"clear") {
        open();
        EmptyClipboard();
        CloseClipboard();
    } else if (what == L"message") {
        // What our program says to the user, and then its button is pressed.
        const auto box = FindWindowW(L"#32770", L"ChubbyLight");
        wchar_t words[2000]{};
        if (box) {
            GetDlgItemTextW(box, 0xFFFF, words, 2000);
            PostMessageW(box, WM_CLOSE, 0, 0);
        }
        std::cout << json{{"text",narrow(words)}}.dump() << std::endl;
    } else if (what == L"copy-files") {
        std::wstring names;
        for (int i = 3; i < argc; ++i) names += argv[i], names += L'\0';
        names += L'\0';
        std::string data(sizeof(DROPFILES) + names.size() * 2, '\0');
        const auto head = reinterpret_cast<DROPFILES *>(data.data());
        head->pFiles = sizeof(DROPFILES);
        head->fWide = TRUE;
        std::memcpy(data.data() + sizeof(DROPFILES), names.data(), names.size() * 2);
        open();
        EmptyClipboard();
        set(CF_HDROP, data.data(), data.size());
        CloseClipboard();
    } else if (what == L"read") {
        open();
        const auto text = get(CF_UNICODETEXT);
        // Row by row, as a program would draw it.
        auto pixels = json::array();
        if (const auto bitmap = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP))) {
            BITMAP about{};
            GetObjectW(bitmap, sizeof(about), &about);
            const auto screen = CreateCompatibleDC(nullptr);
            SelectObject(screen, bitmap);
            for (int i = 0; i < std::min(about.bmWidth * about.bmHeight, 100l); ++i) {
                const auto color = GetPixel(screen, i % about.bmWidth, i / about.bmWidth);
                pixels.push_back(GetRValue(color) << 16 | GetGValue(color) << 8 | GetBValue(color));
            }
            DeleteDC(screen);
        }
        std::cout << json{{"text",narrow(reinterpret_cast<const wchar_t *>(text.data()))},{"html",get(html).c_str()},{"png",get(png).size()},
                          {"pixels",pixels},{"secret",bool(IsClipboardFormatAvailable(secret))},{"files",bool(IsClipboardFormatAvailable(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW)))}}.dump() << std::endl;
        CloseClipboard();
    } else if (what == L"paste") {
        // What Explorer does when someone pastes into a folder.
        using Microsoft::WRL::ComPtr;
        ComPtr<IDataObject> data;
        ComPtr<IShellItem> folder;
        ComPtr<IDropTarget> target;
        ComPtr<IDataObjectAsyncCapability> background;
        CHECK(SUCCEEDED(OleGetClipboard(&data)) && SUCCEEDED(SHCreateItemFromParsingName(argv[3], nullptr, IID_PPV_ARGS(&folder))) &&
              SUCCEEDED(folder->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&target))));
        DWORD effect = DROPEFFECT_COPY;
        CHECK(SUCCEEDED(target->DragEnter(data.Get(), MK_LBUTTON, {}, &effect)));
        effect = DROPEFFECT_COPY;
        const auto result = target->Drop(data.Get(), MK_LBUTTON, {}, &effect);
        BOOL working = SUCCEEDED(data.As(&background));
        for (MSG message; working && SUCCEEDED(background->InOperation(&working)) && working; Sleep(20))
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        std::cout << json{{"result",result}}.dump() << std::endl;
    }
    OleUninitialize();
    return 0;
}

struct Station {
    std::wstring name;
    HWINSTA station;
    HDESK desktop;
    // Windows gives everyone one without a title, and more of them only to an administrator.
    explicit Station(const wchar_t *title = nullptr) : name(title ? title + std::to_wstring(GetCurrentProcessId()) : L"") {
        const auto before = GetProcessWindowStation();
        station = CreateWindowStationW(title ? name.c_str() : nullptr, 0, GENERIC_ALL, nullptr);
        CHECK(station && SetProcessWindowStation(station));
        desktop = CreateDesktopW(L"default", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        CHECK(SetProcessWindowStation(before) && desktop);
        wchar_t given[256];
        CHECK(GetUserObjectInformationW(station, UOI_NAME, given, sizeof(given), nullptr));
        name = given;
        CHECK(_wcsicmp(name.c_str(), L"WinSta0") != 0); // Never run clipboard tests on the user's station.
    }
};

struct Process {
    Handle process, input, output;
    Process(const Station &at, const fs::path &file, const std::wstring &arguments) {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE in, to, from, out;
        CHECK(CreatePipe(&in, &to, &inherit, 0) && CreatePipe(&from, &out, &inherit, 0));
        const Handle theirs(in), theirs2(out);
        input.reset(to);
        output.reset(from);
        SetHandleInformation(to, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(from, HANDLE_FLAG_INHERIT, 0);
        auto desktop = at.name + L"\\default", line = L"\"" + file.wstring() + L"\" " + arguments;
        STARTUPINFOW start{sizeof(start)};
        start.lpDesktop = desktop.data();
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = in;
        start.hStdOutput = out;
        start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION child{};
        CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &child));
        CloseHandle(child.hThread);
        process.reset(child.hProcess);
    }
    ~Process() { TerminateProcess(process.get(), 0); }
    void send(const json &line) const {
        const auto text = line.dump() + "\n";
        DWORD count;
        CHECK(WriteFile(input.get(), text.data(), DWORD(text.size()), &count, nullptr));
    }
    bool running() const { return WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT; }
};

static fs::path self() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

static json at(const Station &pc, const std::wstring &arguments) {
    const Process program(pc, self(), L"--at " + arguments);
    std::string answer;
    char part[4096];
    for (DWORD count; ReadFile(program.output.get(), part, sizeof(part), &count, nullptr) && count;) answer.append(part, count);
    WaitForSingleObject(program.process.get(), 60000);
    DWORD code = 1;
    CHECK(GetExitCodeProcess(program.process.get(), &code) && !code);
    return answer.empty() ? json() : json::parse(answer);
}

template<class Test> static bool soon(Test test, int seconds = 5) {
    for (const auto end = GetTickCount64() + seconds * 1000; GetTickCount64() < end; Sleep(5)) if (test()) return true;
    return false;
}

// Everything in a folder, with its content and time.
static std::map<std::string, std::string> inventory(const fs::path &folder) {
    std::map<std::string, std::string> all;
    for (const auto &item : fs::recursive_directory_iterator(folder)) {
        const auto name = narrow(item.path().lexically_relative(folder).wstring());
        all[name] = item.is_directory() ? "folder" : std::to_string(std::hash<std::string>{}(content(item.path()))) + "/" + std::to_string(item.last_write_time().time_since_epoch().count() / 20'000'000);
    }
    return all;
}

// One PC that watches another one, with the programs of both, and the services between them.
struct Stream {
    const std::string me, other;
    const std::wstring name;
    Process guest;
    std::string another;  // A second PC that is watched at the same time.
    std::unique_ptr<Process> guest2;
    std::atomic<bool> closed = false, watched = true;
    std::unique_ptr<Process> companion;
    std::mutex mutex;
    std::vector<std::shared_ptr<LocalPipe>> ends;
    std::atomic<int> connections = 0;
    std::atomic<uint64_t> passed = 0;

    static std::wstring announce(const std::wstring &name) {
        SetEnvironmentVariableW(L"CHUBBY_INSTALLATION", name.c_str());
        return name;
    }

    Stream(const fs::path &feature, const Station &here, char mine, const Station &there, char theirs) :
        me(64, mine), other(64, theirs), name(announce(L"CopyTest" + std::wstring(1, wchar_t(mine)) + std::to_wstring(GetCurrentProcessId()))),
        guest(there, feature, L"--guest"), companion(std::make_unique<Process>(here, feature, L"--companion")) {
        std::thread([this] {
            for (;;) {
                std::shared_ptr<LocalPipe> from = LocalPipe::create(L"Features." + name, L"S-1-1-0", nullptr, true);
                if (!from || !from->accept(INFINITE)) continue;
                std::string order;
                while (order.find('\n') == order.npos && from->read(order)) {}
                const auto to_whom = json::parse(order).at("to").get<std::string>();
                CHECK(to_whom == other || to_whom == another);
                if (closed) continue;
                const auto channel = "CopyTest." + narrow(name) + std::to_string(GetTickCount64());
                std::shared_ptr<LocalPipe> to = LocalPipe::create({channel.begin(), channel.end()}, L"S-1-1-0");
                (to_whom == other ? guest : *guest2).send({{"channel",channel}});
                (to_whom == other ? guest : *guest2).send({{"watched",watched.load()}});
                if (!to || !to->accept(3000)) continue;
                from->write("{\"ok\":true}\n");
                std::lock_guard lock(mutex);
                ends = {from, to};
                ++connections;
                for (const auto &[a, b] : {std::pair{from, to}, std::pair{to, from}}) std::thread([this, a, b] {
                    for (std::string bytes; a->read(bytes) && b->write(bytes); bytes.clear()) passed += bytes.size();
                    a->release();
                    b->release();
                }).detach();
            }
        }).detach();
    }

    void cut() {
        std::lock_guard lock(mutex);
        for (const auto &end : ends) DisconnectNamedPipe(end->get());
    }
    void enter(DWORD front) const {
        auto streams = json::array({{{"peer",other},{"windows",{4242}}}});
        if (guest2) streams.push_back({{"peer",another},{"windows",{4343}}});
        companion->send({{"self",me},{"watching",streams},{"front",front}});
    }
};

// A PC that someone has taken over. It says what it wants to the program of a normal one.
struct Hijacked {
    std::unique_ptr<Talk> talk;

    void say(json line, const std::string &data = {}) const {
        line["bytes"] = data.size();
        talk->say(line);
        if (!data.empty()) talk->give(data);
    }
    // What the other one answers, or why not.
    std::string ask(json line, const std::string &data = {}) const {
        line["ask"] = 7;
        say(line, data);
        for (;;) {
            const auto answer = talk->hear();
            std::string bytes(answer.at("bytes").get<size_t>(), '\0');
            for (size_t at = 0; at < bytes.size();) at += talk->take(bytes.data() + at, bytes.size() - at);
            if (answer.contains("answer")) return answer.contains("problem") ? "no: " + answer.at("problem").get<std::string>() : bytes;
        }
    }
};

static size_t memory(const Process &program) {
    PROCESS_MEMORY_COUNTERS_EX use{};
    CHECK(GetProcessMemoryInfo(program.process.get(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&use), sizeof(use)));
    return use.PrivateUsage;
}

static void attacks(const fs::path &feature, const fs::path &folder, const Station &here, const Station &there) {
    const auto text = [&](const Station &pc) { return at(pc, L"read").at("text").get<std::string>(); };
    const auto name = Stream::announce(L"CopyAttack" + std::to_wstring(GetCurrentProcessId()));
    const std::string me(64, 'A'), evil(64, 'B'), friendly(64, 'C');
    std::ofstream(folder / L"private.txt") << "for the friend only";
    // It is watched by a normal PC, and so is a friendly one.
    const Process companion(here, feature, L"--companion");
    const auto enter = [&](DWORD front) {
        companion.send({{"self",me},{"watching",{{{"peer",evil},{"windows",{1}}}, {{"peer",friendly},{"windows",{2}}}}},{"front",front}});
    };
    const auto meet = [&] {
        for (;;) {
            auto pipe = LocalPipe::create(L"Features." + name, L"S-1-1-0", nullptr, true);
            CHECK(pipe && pipe->accept(10000));
            auto talk = std::make_unique<Talk>(std::move(pipe));
            const auto to = talk->hear().at("to").get<std::string>();
            talk->say({{"ok",true}});
            return std::pair{to, Hijacked{std::move(talk)}};
        }
    };
    at(here, L"copy account-1234");
    enter(9);
    auto [first, one] = meet();
    auto [second, two] = meet();
    auto &foe = first == evil ? one : two, &pal = first == evil ? two : one;
    foe.say({{"here",true}});
    CHECK(foe.ask({{"copy","B.1.1"},{"files",false},{"formats",{{"text",8}}}}, std::string("e\0v\0\0\0\0\0", 8)).starts_with("no: ") && text(here) == "account-1234");
    foe.ask({{"clear",""}});
    CHECK(text(here) == "account-1234");
    at(here, L"copy-files \"" + (folder / L"private.txt").wstring() + L"\"");
    enter(2);
    json offer;
    while (!(offer = pal.talk->hear()).contains("copy")) {}
    const auto listed = pal.ask({{"list",offer.at("copy")}});
    CHECK(listed.find("private.txt") != std::string::npos && pal.ask({{"list",offer.at("copy")}}) == listed);
    CHECK(foe.ask({{"list",offer.at("copy")}}).starts_with("no: ") && foe.ask({{"read",offer.at("copy")},{"file",0},{"at",0},{"size",5}}).starts_with("no: "));
    passed_so_far("a hijacked PC can't change a clipboard uninvited, and gets no files that were copied for another one");
    const auto limit = [&](const wchar_t *choice) {
        const Process change(here, feature, choice);
        DWORD code = 1;
        CHECK(WaitForSingleObject(change.process.get(), 3000) == WAIT_OBJECT_0 && GetExitCodeProcess(change.process.get(), &code) && !code);
    };
    limit(L"--mode1");
    CHECK(pal.ask({{"list",offer.at("copy")}}).starts_with("no: "));
    CHECK(pal.ask({{"read",offer.at("copy")},{"file",0},{"at",0},{"size",5}}).starts_with("no: "));
    limit(L"--mode2");
    CHECK(pal.ask({{"copy","C.2"},{"files",false},{"formats",json::array({{"PNG",4},{"text",4}})}}, std::string("dataX\0\0\0",8)).empty());
    CHECK(text(here) == "X" && at(here,L"read").at("png") == 0);
    pal.ask({{"copy","C.3"},{"files",true},{"formats",json::array()}});
    CHECK(pal.ask({{"copy","C.4"},{"files",false},{"formats",json::array({{"PNG",4},{"HTML Format",4},{"Rich Text Format",4}})}}, "datadataabcd").empty());
    CHECK(text(here) == "X");
    CHECK(!RegDeleteKeyW(HKEY_CURRENT_USER, (L"Software\\ChubbyLight\\Tests\\" + name).c_str()));
    passed_so_far("tightening clipboard sharing blocks old file offers and ignores incoming pictures and files");
    foe.talk->say({{"told","much"},{"bytes",150'000'000}});
    Sleep(500);
    CHECK(memory(companion) < 60'000'000);
    pal.talk->give("{\"bytes\":0,\"ask\":" + std::string(100000, '[') + std::string(100000, ']') + "}\n");
    Sleep(500);
    CHECK(companion.running());
    passed_so_far("and neither its claims nor its nonsense take memory or end the program");

    // It comes back, and this time the user is in its picture.
    std::ofstream(folder / L"large.bin", std::ios::binary) << std::string(3'000'000, 'x');
    foe.talk.reset();
    enter(9);
    at(here, L"copy-files \"" + (folder / L"large.bin").wstring() + L"\"");
    enter(1);
    std::unique_ptr<Hijacked> again;
    while (!again) if (auto [who, connection] = meet(); who == evil) again = std::make_unique<Hijacked>(std::move(connection));
    while (!(offer = again->talk->hear()).contains("copy")) {}
    again->say({{"answer",offer.at("ask")}});
    CHECK(again->ask({{"list",offer.at("copy")}}).find("large.bin") != std::string::npos);
    const auto usual = memory(companion);
    try {
        for (int i = 0; i < 5000; ++i) again->say({{"ask",100 + i},{"read",offer.at("copy")},{"file",0},{"at",0},{"size",1024 * 1024}});
    } catch (const std::exception &) { /* It was thrown out. */ }
    Sleep(500);
    CHECK(memory(companion) < usual + 40'000'000);
    again.reset();
    while (!again) if (auto [who, connection] = meet(); who == evil) again = std::make_unique<Hijacked>(std::move(connection));
    CHECK(!again->ask({{"copy","B.1.9"},{"files",true},{"formats",json::array()}}).starts_with("no: "));
    fs::create_directories(folder / L"flood");
    std::jthread pasting([&] { at(here, L"paste \"" + (folder / L"flood").wstring() + L"\""); });
    json wish;
    while (!(wish = again->talk->hear()).contains("list")) {}
    std::string flood;
    while (flood.size() < 40'000'000) flood += "[\"a\",0,0,false,0]\n";
    again->say({{"answer",wish.at("ask")}}, flood);
    pasting.join();
    CHECK(memory(companion) < usual + 150'000'000 && fs::is_empty(folder / L"flood"));
    CHECK(soon([&] { return at(here, L"message").at("text").get<std::string>().find("More than 200,000 files") != std::string::npos; }));
    passed_so_far("it can't fill the memory with questions or an endless list of files");

    // The other way round: it once watched this one.
    const Process guest(there, feature, L"--guest");
    const std::string channel = "CopyAttackChannel" + std::to_string(GetCurrentProcessId());
    auto pipe = LocalPipe::create({channel.begin(), channel.end()}, L"S-1-1-0");
    guest.send({{"channel",channel}});
    guest.send({{"watched",false}});
    CHECK(pipe && pipe->accept(5000));
    const Hijacked late{std::make_unique<Talk>(std::move(pipe))};
    late.talk->say({{"from",evil},{"to",me},{"bytes",0}});
    at(there, L"copy bank-password");
    late.say({{"here",true}});
    CHECK(late.ask({{"copy","B.1.2"},{"files",false},{"formats",{{"text",4}}}}, std::string("e\0\0\0", 4)).starts_with("no: ") && text(there) == "bank-password");
    at(there, L"copy another-password");
    late.say({{"here",true}});
    auto leaked = std::async(std::launch::async, [&] {
        try {
            while (!late.talk->hear().contains("copy")) {}
            return true;
        } catch (const Talk::Gone &) { return false; }
    });
    Sleep(2500);
    late.talk->end();
    CHECK(!leaked.get());
    passed_so_far("after the stream the watched PC gives and takes nothing");
}

static void test(const fs::path &feature, const fs::path &folder) {
    const Station here(L"ChubbyHere"), there(L"ChubbyThere"), third(L"ChubbyThird");
    attacks(feature, folder, here, third);
    at(here, L"clear");
    // They live until the end of this process, as their threads do.
    auto &stream = *new Stream(feature, here, 'A', there, 'B');
    auto &connections = stream.connections;
    auto &passed = stream.passed;
    const auto cut = [&] { stream.cut(); };
    const auto enter = [&](DWORD front) { stream.enter(front); };
    const auto text = [&](const Station &pc) { return at(pc, L"read").at("text").get<std::string>(); };

    at(here, L"copy \"Grüße 你好 🎉\" rich");
    enter(1);
    CHECK(soon([&] { return connections == 1; }));
    Sleep(500);
    CHECK(text(there).empty() && passed < 1000);
    passed_so_far("nothing leaves this PC while the stream is only open");
    enter(4242);
    CHECK(soon([&] { return text(there) == "Grüße 你好 🎉"; }));
    const auto rich = at(there, L"read");
    CHECK(rich.at("html") == "Version:0.9 <b>bold</b>" && rich.at("png").get<size_t>() >= 20'000'000 && rich.at("secret") == true);
    passed_so_far("going into the stream takes the clipboard along, with formats, a large picture and the mark of a password");
    const auto key = L"Software\\ChubbyLight\\Tests\\" + stream.name;
    const DWORD onlyText = 2;
    CHECK(!RegSetKeyValueW(HKEY_CURRENT_USER,key.c_str(),L"Clipboard",REG_DWORD,&onlyText,sizeof(onlyText)));
    const auto startText = passed.load();
    at(here, L"copy formatted rich");
    CHECK(soon([&] { return text(there) == "formatted"; }));
    const auto filtered = at(there, L"read");
    CHECK(filtered.at("secret") == true && filtered.at("html") == "" && filtered.at("png") == 0 && passed - startText < 10000);
    CHECK(!RegDeleteKeyW(HKEY_CURRENT_USER,key.c_str()));
    passed_so_far("text only keeps password marks and excludes rich formats and picture bytes");
    at(there, L"copy over-there");
    CHECK(soon([&] { return text(here) == "over-there"; }));
    at(here, L"copy while-inside");
    CHECK(soon([&] { return text(there) == "while-inside"; }));
    const auto before = passed.load();
    enter(1);
    enter(4242);
    Sleep(500);
    CHECK(passed - before < 1000 && text(here) == "while-inside" && text(there) == "while-inside");
    passed_so_far("both directions while inside, and nothing goes twice or in circles");
    enter(1);
    at(there, L"copy just-after");
    CHECK(soon([&] { return text(here) == "just-after"; }));
    Sleep(5500);
    at(there, L"copy much-later");
    Sleep(700);
    CHECK(text(here) == "just-after");
    passed_so_far("a copy right after leaving still arrives, a later one doesn't");
    at(here, L"copy password");
    enter(4242);
    CHECK(soon([&] { return text(there) == "password"; }));
    enter(1);
    at(here, L"clear");
    CHECK(soon([&] { return text(there).empty(); }));
    at(here, L"copy password");
    enter(4242);
    CHECK(soon([&] { return text(there) == "password"; }));
    enter(1);
    Sleep(5500);
    at(there, L"copy their-own");
    at(here, L"clear");
    Sleep(500);
    CHECK(text(there) == "their-own");
    passed_so_far("a password that is cleared here is cleared there too, and nothing else is");

    // A copy during a break arrives afterwards, and an old one doesn't come back over a newer one.
    enter(4242);
    at(there, L"copy newer");
    CHECK(soon([&] { return text(here) == "newer"; }));
    const auto reconnect = [&] {
        const int now = connections;
        stream.closed = false;
        CHECK(soon([&] { return connections > now; }));
        Sleep(500);
    };
    stream.closed = true;
    cut();
    at(there, L"copy newest");
    Sleep(300);
    reconnect();
    CHECK(soon([&] { return text(here) == "newest"; }) && text(there) == "newest");
    stream.closed = true;
    cut();
    at(here, L"copy during-the-break");
    Sleep(300);
    reconnect();
    CHECK(soon([&] { return text(there) == "during-the-break"; }));
    passed_so_far("a break of the connection loses no copy and brings back no old one");

    const auto source = folder / L"Quelle ä", deep = source / L"one" / L"two";
    fs::create_directories(deep);
    fs::create_directories(source / L"empty");
    std::string bytes(120'000'000, '\0');
    std::mt19937_64 random(1);
    for (size_t i = 0; i + 8 <= bytes.size(); i += 8) reinterpret_cast<uint64_t &>(bytes[i]) = random();
    std::ofstream(source / L"large.bin", std::ios::binary) << bytes;
    std::ofstream(folder / L"single.txt", std::ios::binary) << "single";
    std::ofstream(source / L"nothing.txt", std::ios::binary);
    for (int i = 0; i < 100; ++i) std::ofstream(deep / (std::to_wstring(i) + L" 你好.txt"), std::ios::binary) << i;
    const auto paste = [&](const Station &pc, const wchar_t *to) {
        fs::create_directories(folder / to);
        CHECK(at(pc, L"paste \"" + (folder / to).wstring() + L"\"").at("result") == S_OK);
        return folder / to;
    };
    at(here, L"copy-files \"" + source.wstring() + L"\" \"" + (folder / L"single.txt").wstring() + L"\"");
    enter(4242);
    CHECK(soon([&] { return at(there, L"read").at("files") == true; }));
    CHECK(passed < 30'000'000 * 3);
    auto start = GetTickCount64();
    auto result = paste(there, L"to-there");
    std::printf("120 MB and 103 files in %llu ms\n", GetTickCount64() - start);
    CHECK(inventory(result / L"Quelle ä") == inventory(source) && content(result / L"single.txt") == "single");
    passed_so_far("files and folders arrive complete when they are pasted, with their times");
    at(there, L"copy-files \"" + source.wstring() + L"\"");
    CHECK(soon([&] { return at(here, L"read").at("files") == true; }));
    const int before_cuts = connections;
    std::jthread cutter([&] {
        const auto already = passed.load();
        for (int i = 1; i <= 3; ++i) {
            CHECK(soon([&] { return connections == before_cuts + i - 1 && passed - already > uint64_t(i) * 20'000'000; }, 30));
            cut();
        }
    });
    result = paste(here, L"to-here");
    cutter.join();
    CHECK(connections == before_cuts + 3 && inventory(result / L"Quelle ä") == inventory(source));
    passed_so_far("and back, although the connection broke three times in the middle");
    // Someone copies something else while a paste waits for the network. No program may have to wait with it.
    at(here, L"copy-files \"" + source.wstring() + L"\"");
    CHECK(soon([&] { return at(there, L"read").at("files") == true; }));
    std::jthread pasting([&] { result = paste(there, L"interrupted"); });
    const auto already = passed.load();
    CHECK(soon([&] { return passed - already > 20'000'000; }));
    stream.closed = true;
    cut();
    Sleep(500);
    start = GetTickCount64();
    at(there, L"copy meanwhile");
    CHECK(GetTickCount64() - start < 1500 && text(there) == "meanwhile");
    reconnect();
    pasting.join();
    CHECK(inventory(result / L"Quelle ä") == inventory(source));
    passed_so_far("a paste that waits for the network holds nobody up, and then it finishes");
    // Something can't be copied.
    fs::create_directories(folder / L"mixed");
    std::ofstream(folder / L"mixed" / L"good.txt") << "good";
    std::ofstream(folder / L"mixed" / L"locked.txt") << "locked";
    CHECK(!_wsystem((L"mklink /j \"" + (folder / L"mixed" / L"circle").wstring() + L"\" \"" + folder.wstring() + L"\" >nul").c_str()));
    at(here, L"copy-files \"" + (folder / L"mixed").wstring() + L"\"");
    CHECK(soon([&] { return at(there, L"read").at("files") == true; }));
    result = paste(there, L"mixed-there");
    std::string message;
    CHECK(soon([&] { return !(message = at(there, L"message").at("text").get<std::string>()).empty(); }));
    CHECK(message.find("mixed\\circle: This is only a link") != message.npos && inventory(result / L"mixed").size() == 2);
    passed_so_far("what can't be copied is named, and the rest arrives");
    at(there, L"copy-files \"" + source.wstring() + L"\"");
    CHECK(soon([&] { return at(here, L"read").at("files") == true; }));
    stream.watched = false;
    stream.guest.send({{"watched",false}});
    stream.companion->send({{"self",stream.me},{"watching",json::array()}});
    Sleep(3000);
    CHECK(stream.companion->running());
    result = paste(here, L"after-the-stream");
    CHECK(inventory(result / L"Quelle ä") == inventory(source));
    at(here, L"copy something-else");
    CHECK(soon([&] { return !stream.companion->running(); }, 40));  // The other PC read files a moment ago.
    CHECK(text(here) == "something-else");
    passed_so_far("files can still be pasted after the stream, and then the program ends by itself");

    // Two streams at the same time. A copy from the first one also gets to the second one, even if it comes a little late.
    auto &both = *new Stream(feature, here, 'G', there, 'H');
    both.another = std::string(64, 'I');
    both.guest2 = std::make_unique<Process>(third, feature, L"--guest");
    both.enter(4242);
    CHECK(soon([&] { return both.connections == 2; }));
    Sleep(300);
    at(there, L"copy from-the-first");
    CHECK(soon([&] { return text(here) == "from-the-first"; }));
    both.enter(4343);
    CHECK(soon([&] { return text(third) == "from-the-first"; }));
    both.enter(4242);
    both.enter(4343);
    at(there, L"copy a-little-late");
    CHECK(soon([&] { return text(here) == "a-little-late" && text(third) == "a-little-late"; }));
    both.companion.reset();
    passed_so_far("a copy from one stream gets to the next one");

    // The first PC watches the second one, which shows the third one.
    auto &front = *new Stream(feature, here, 'D', there, 'E');
    auto &back = *new Stream(feature, there, 'E', third, 'F');
    front.enter(4242);
    back.enter(4242);
    CHECK(soon([&] { return front.connections == 1 && back.connections == 1; }));
    Sleep(500);
    at(here, L"copy all-the-way");
    CHECK(soon([&] { return text(third) == "all-the-way"; }));
    at(third, L"copy and-back");
    CHECK(soon([&] { return text(here) == "and-back"; }));
    at(here, L"copy-files \"" + source.wstring() + L"\"");
    CHECK(soon([&] { return at(third, L"read").at("files") == true; }));
    result = paste(third, L"to-the-third");
    CHECK(inventory(result / L"Quelle ä") == inventory(source));
    at(third, L"copy-files \"" + source.wstring() + L"\"");
    Sleep(300);
    CHECK(soon([&] { return at(here, L"read").at("files") == true; }));
    result = paste(here, L"from-the-third");
    CHECK(inventory(result / L"Quelle ä") == inventory(source));
    passed_so_far("a copy passes through a PC in the middle, text and files, in both directions");
}

// One PC for a phone, see tests/phone/app/Touch.kt. The phone comes here instead of to a service. It also says what someone does at the PC: {"do":"copy hello"}.
static void phone(const fs::path &feature, u_short port) {
    const Station pc;
    // Keep the parent on the isolated station too, including when a child inherits its desktop.
    CHECK(SetProcessWindowStation(pc.station) && SetThreadDesktop(pc.desktop));
    Stream::announce(L"PhoneTest" + std::to_wstring(GetCurrentProcessId()));
    const Process guest(pc, feature, L"--guest");
    guest.send({{"watched",true}});
    WSADATA about;
    CHECK(!WSAStartup(MAKEWORD(2, 2), &about));
    const auto door = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in here{AF_INET, htons(port)};
    here.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(!bind(door, reinterpret_cast<sockaddr *>(&here), sizeof(here)) && !listen(door, 9));
    std::puts("ready");
    SOCKET talking = INVALID_SOCKET;
    for (int number = 0;; ++number) {
        const auto caller = accept(door, nullptr, nullptr);
        std::string line;
        for (char letter = 0; letter != '\n' && recv(caller, &letter, 1, 0) == 1;) line += letter;
        if (const auto order = json::parse(line).value("do", std::string()); !order.empty()) {
            json answer;
            if (order == "cut") shutdown(talking, SD_BOTH);
            else if (order == "nonsense") send(talking, "nonsense\n", 9, 0);
            else answer = at(pc, wide(order));
            const auto text = (answer.is_null() ? "{}" : answer.dump()) + "\n";
            send(caller, text.data(), int(text.size()), 0);
            closesocket(caller);
            continue;
        }
        talking = caller;
        const auto channel = "CopyPhone." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(number);
        const std::shared_ptr<LocalPipe> to = LocalPipe::create(wide(channel), L"S-1-1-0");
        guest.send({{"channel",channel}});
        CHECK(to && to->accept(3000) && to->write(line));
        std::thread([to, caller] {
            for (std::string bytes; to->read(bytes); bytes.clear()) for (size_t sent = 0; sent < bytes.size();) {
                const auto count = send(caller, bytes.data() + sent, int(bytes.size() - sent), 0);
                if (count <= 0) return;
                sent += size_t(count);
            }
            shutdown(caller, SD_BOTH);
        }).detach();
        std::thread([to, caller] {
            char part[65536];
            for (int count; (count = recv(caller, part, sizeof(part), 0)) > 0 && to->write({part, size_t(count)});) {}
            to->stop();
        }).detach();
    }
}

int wmain(int argc, wchar_t **argv) try {
    if (argc > 2 && !wcscmp(argv[1], L"--at")) return program(argc, argv);
    // Whatever happens, everything it started ends with it.
    const auto job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    CHECK(SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) && AssignProcessToJobObject(job, GetCurrentProcess()));
    if (argc == 4 && !wcscmp(argv[1], L"--phone")) {
        setvbuf(stdout, nullptr, _IONBF, 0);
        phone(argv[2], u_short(_wtoi(argv[3])));
    }
    CHECK(argc == 3);
    // An administrator's window is hidden. What it says goes into a file.
    freopen((fs::path(argv[2]) / "report.txt").string().c_str(), "w", stdout);
    freopen((fs::path(argv[2]) / "errors.txt").string().c_str(), "w", stderr);
    setvbuf(stdout, nullptr, _IONBF, 0);
    test(argv[1], argv[2]);
    ExitProcess(0);
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    std::fflush(stderr);
    ExitProcess(1);
}
