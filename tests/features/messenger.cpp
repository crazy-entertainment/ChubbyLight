// Messages and files between two PCs, each a folder with messages and a desktop of its own. The test plays their services, passes on what
// the two programs say, and can cut that. messenger-test.exe <Messenger.exe> <empty folder>
#include "Files.h"
#include "album.h"
#include "web_card.h"
#include "Talk.h"
#include "Text.h"
#include <set>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using nlohmann::json;
using Handle = chubby::LocalHandle;
using chubby::LocalPipe;
#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed, line " + std::to_string(__LINE__) + ": " #test); } while (0)

static std::wstring program;
static fs::path elsewhere;  // The desktop of "two" can be on another drive.

template<class Test> static bool soon(Test test) {
    for (const auto end = GetTickCount64() + 5000; GetTickCount64() < end; Sleep(20)) if (test()) return true;
    return false;
}

static std::string content(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Child {
    Handle process, input, output;
    std::string text;
    Child(const std::wstring &argument) {
        SECURITY_ATTRIBUTES shared{sizeof(shared), nullptr, TRUE};
        HANDLE in, orders, answers, out;
        CHECK(CreatePipe(&in, &orders, &shared, 0) && CreatePipe(&answers, &out, &shared, 1 << 20));
        SetHandleInformation(orders, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(answers, HANDLE_FLAG_INHERIT, 0);
        input.reset(orders);
        output.reset(answers);
        const Handle its(in), other(out);
        STARTUPINFOW start{sizeof(start)};
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = in;
        start.hStdOutput = out;
        auto line = L"\"" + program + L"\" \"";
        // As every program expects it: a quotation mark gets a backslash, and so does each backslash right before one.
        size_t slashes = 0;
        for (const auto letter : argument) {
            if (letter == L'"') line.append(slashes + 1, L'\\');
            slashes = letter == L'\\' ? slashes + 1 : 0;
            line += letter;
        }
        line += L"\"";
        PROCESS_INFORMATION child{};
        CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &child));
        CloseHandle(child.hThread);
        process.reset(child.hProcess);
    }
    ~Child() { TerminateProcess(process.get(), 0); }
    void order(const json &what) const {
        const auto line = what.dump() + "\n";
        DWORD count;
        CHECK(WriteFile(input.get(), line.data(), DWORD(line.size()), &count, nullptr));
    }
    // A line of its output, or nothing at the end.
    std::string line() {
        for (;;) {
            if (const auto end = text.find('\n'); end != text.npos) {
                const auto found = text.substr(0, end);
                text.erase(0, end + 1);
                return found;
            }
            char bytes[4096];
            DWORD count = 0;
            if (!ReadFile(output.get(), bytes, sizeof(bytes), &count, nullptr) || !count) return {};
            text.append(bytes, count);
        }
    }
};

// Both services. The PC "two" can be off, and the way can break after some bytes.
struct House {
    const std::wstring name = L"MessengerTest" + std::to_wstring(GetCurrentProcessId());
    const fs::path one, two, desktop;
    std::atomic<bool> on = true, open = true;
    std::atomic<long long> breaks = -1, passed = 0;
    std::atomic<int> told = 0;
    std::unique_ptr<Child> guest;
    std::thread reader, waiter;
    std::vector<std::jthread> workers;
    explicit House(const fs::path &folder, unsigned mask = 3) : one(folder / "one"), two(folder / "two"), desktop((elsewhere.empty() ? folder : elsewhere / folder.filename()) / "desktop") {
        fs::create_directories(folder);
        fs::create_directories(desktop);
        SetEnvironmentVariableW(L"CHUBBY_INSTALLATION", name.c_str());
        SetEnvironmentVariableW(L"CHUBBY_DESKTOP", desktop.c_str());
        SetEnvironmentVariableW(L"CHUBBY_MESSAGES", two.c_str());
        guest = std::make_unique<Child>(L"--guest=" + std::to_wstring(mask));
        SetEnvironmentVariableW(L"CHUBBY_MESSAGES", one.c_str());
        reader = std::thread([this] { while (!guest->line().empty()) { ++told; guest->order({{"noted",true}}); } });
        waiter = std::thread([this] {
            while (open) {
                std::shared_ptr<LocalPipe> from = LocalPipe::create(L"Features." + name, L"S-1-1-0", nullptr, true);
                if (!from || !from->accept(500)) continue;
                workers.emplace_back([this, from] { try { serve(from); } catch (const std::exception &) { /* The way is broken. */ } });
            }
        });
    }
    ~House() {
        open = false;
        waiter.join();
        TerminateProcess(guest->process.get(), 0);
        reader.join();
        workers.clear();
    }
    void serve(const std::shared_ptr<LocalPipe> &from) {
        std::string wish;
        while (wish.find('\n') == wish.npos) if (!from->read(wish, 5000)) return;
        CHECK(json::parse(wish).at("to") == "two" && json::parse(wish).at("feature") == "Messenger");
        if (!on) { from->write("{\"ok\":false,\"reason\":\"unreachable\"}\n"); from->release(); return; }
        static std::atomic<int> count = 0;
        const auto channel = "MessengerChannel" + std::to_string(GetCurrentProcessId()) + "." + std::to_string(++count);
        std::shared_ptr<LocalPipe> to = LocalPipe::create({channel.begin(), channel.end()}, L"S-1-1-0");
        guest->order({{"channel",channel},{"peer","one"}});
        CHECK(to && to->accept(5000));
        from->write("{\"ok\":true}\n");
        std::thread back([from, to] {
            for (std::string bytes; to->read(bytes); bytes.clear()) if (!from->write(bytes, 10000)) break;
            from->stop();
        });
        for (std::string bytes; from->read(bytes); bytes.clear()) {
            passed += bytes.size();
            if (breaks >= 0 && passed > breaks) break;
            if (!to->write(bytes, 10000)) break;
        }
        to->stop();
        from->stop();
        back.join();
    }
    static json run(const json &wish) { return json::parse(Child(wide(wish.dump())).line()).at("messages"); }
    json refused;
    json deliver() {
        const auto answer = json::parse(Child(L"--deliver").line());
        refused = answer.at("refused");
        return answer.at("messages");
    }
    json there() const {
        // Share Store.cpp's lock so inspection never races replacement of messages.json.
        const auto key = L"Local\\ChubbyLight.Messages." + std::to_wstring(fs::hash_value(two));
        const Handle lock(CreateMutexW(nullptr, FALSE, key.c_str()));
        CHECK(lock && WaitForSingleObject(lock.get(), 10000) == WAIT_OBJECT_0);
        const auto text = content(two / "messages.json");
        ReleaseMutex(lock.get());
        return json::parse(text);
    }
};

// Someone else comes to the PC "two".
static Talk visit(House &house, const char *peer) {
    static std::atomic<int> count = 0;
    const auto channel = "MessengerVisit" + std::to_string(GetCurrentProcessId()) + "." + std::to_string(++count);
    auto pipe = LocalPipe::create({channel.begin(), channel.end()}, L"S-1-1-0");
    house.guest->order({{"channel",channel},{"peer",peer}});
    CHECK(pipe && pipe->accept(5000));
    return Talk(std::move(pipe));
}

// It says something that no real PC would.
static void nonsense(House &house, const json &words) {
    auto talk = visit(house, "evil");
    talk.say(words);
    bool gone = false;
    try { talk.hear(); } catch (const Talk::Gone &) { gone = true; }
    CHECK(gone);
}

int wmain(int argc, wchar_t **argv) try {
    CHECK(argc == 3 || argc == 4);
    if (argc == 4) elsewhere = fs::absolute(argv[3]);
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string url = "https://www.example.org/article";
    CHECK(web::eligible(url));
    for (auto unsafe : {"http://example.org", "https://localhost", "https://127.0.0.1/", "https://[::1]/",
                        "https://a.local", "https://a.b:9999/", "https://a.b.com@other.org/"})
        CHECK(!web::eligible(unsafe));
    CHECK(!web::public_address((const unsigned char *)"\x7f\0\0\1"));
    CHECK(!web::public_address((const unsigned char *)"\xc0\xa8\1\1"));
    const auto card = web::card(url, R"(<title>Page</title><!-- <meta property="og:title" content="No"> -->
        <script>"<meta property='og:title' content='No'>"</script>
        <META content='A &amp; B' PROPERTY="og:title"><meta name="description" content="About &#x41;">
        <meta property="og:image" content="/thumb.jpg"><body>)");
    CHECK(card.at("title") == "A & B" && card.at("description") == "About A" &&
        card.at("image") == "https://www.example.org/thumb.jpg");
    CHECK(web::card(url, "<title>Title</title>").at("title") == "Title");
    CHECK(web::card(url, "<meta name=twitter:title content='Summary'>").at("title") == "Summary");
    CHECK(web::card(url, "<head></head><meta property=og:title content='outside'>").is_null());
    CHECK(web::card(url, "<head><").is_null());
    CHECK(web::card(url, "<meta property=og:image content='file:///test'><body><title>ignore</title>").is_null());
    CHECK(web::card(url, "<meta property='og:title' content='broken>").is_null());
    std::puts("PASS public preview policy, plain metadata, images, fallback and malformed tags");
    program = fs::absolute(argv[1]);
    const fs::path folder = fs::absolute(argv[2]);
    for (unsigned mask : {1u, 2u}) {
        const auto test = folder / std::to_string(mask);
        House limited(test, mask);
        const auto file = test / "Voice note.wav";
        std::ofstream(file) << "attachment";
        limited.run({{"to","two"},{"files",{narrow(file.wstring())}}});
        limited.run({{"to","two"},{"text","hello"}});
        const auto sent = limited.deliver().at("two");
        CHECK(sent[0].at("state") == (mask == 1 ? "blocked" : "sent"));
        CHECK(sent[1].at("state") == (mask == 1 ? "sent" : "blocked"));
        CHECK(limited.there().at("one").size() == 1 && limited.told == 1);
        CHECK(fs::exists(limited.desktop / file.filename()) == (mask == 2));
        if (mask == 1) CHECK(!fs::exists(limited.two / "arriving"));
        CHECK(limited.deliver().at("two") == sent);
    }
    std::puts("PASS receive filters reject disallowed items before transfer and still deliver the next allowed item");
    House house(folder);
    const std::string text = "Hi, \"quoted\" \xF0\x9F\x90\xA4 <b>and</b> \\ plain";
    auto mine = house.run({{"to","two"},{"text",text}});
    CHECK(mine.at("two").size() == 1 && mine.at("two")[0].at("state") == "waiting" && mine.at("two")[0].at("text") == text);
    mine = house.deliver();
    CHECK(mine.at("two")[0].at("state") == "sent");
    auto there = house.there();
    CHECK(there.at("one").size() == 1 && there.at("one")[0].at("text") == text && there.at("one")[0].at("seen") == false && there.at("one")[0].at("mine") == false && house.told == 1);
    std::puts("PASS a message arrives exactly as it was written, and the PC there hears about it");

    house.on = false;
    house.run({{"to","two"},{"text","first"}});
    house.run({{"to","two"},{"text","second"}});
    mine = house.deliver();
    CHECK(mine.at("two")[1].at("state") == "waiting" && mine.at("two")[2].at("state") == "waiting" && house.there().at("one").size() == 1);
    CHECK(house.refused.at("two") == "unreachable");
    house.on = true;
    mine = house.deliver();
    there = house.there();
    CHECK(mine.at("two")[2].at("state") == "sent" && there.at("one").size() == 3 && there.at("one")[1].at("text") == "first" && there.at("one")[2].at("text") == "second");
    CHECK(house.deliver() == mine && house.there().at("one").size() == 3);
    std::puts("PASS messages for a PC that is off wait, and arrive once and in order");

    const auto source = folder / "source";
    fs::create_directories(source / "Holiday" / "Day 1");
    std::string large(60'000'000, '\0');
    for (size_t i = 0; i < large.size(); ++i) large[i] = char(i * 31 + i / 777);
    std::ofstream(source / "film.bin", std::ios::binary) << large;
    std::ofstream(source / "Holiday" / "Day 1" / "a.txt") << "sun";
    std::ofstream(house.desktop / "film.bin") << "mine";  // Someone has a file with this name already.
    house.breaks = house.passed + 25'000'000;
    house.run({{"to","two"},{"files",{narrow((source / "film.bin").wstring()), narrow((source / "Holiday").wstring()), narrow((source / "nothing").wstring())}}});
    mine = house.deliver();
    CHECK(mine.at("two").size() == 5 && mine.at("two")[3].at("state") == "waiting" && std::distance(fs::directory_iterator(house.desktop), {}) == 1);
    house.breaks = -1;
    const auto before = house.passed.load();
    mine = house.deliver();
    CHECK(mine.at("two")[3].at("state") == "sent" && mine.at("two")[4].at("state") == "sent");
    CHECK(content(house.desktop / "film.bin") == "mine" && content(house.desktop / "film (2).bin") == large && content(house.desktop / "Holiday" / "Day 1" / "a.txt") == "sun");
    std::printf("the second attempt brought %lld of 60 MB\n", (house.passed - before) / 1'000'000);
    CHECK(house.passed - before < 45'000'000 && !fs::exists(house.two / "arriving" / wide(mine.at("two")[3].at("id").get<std::string>())));
    CHECK(house.there().at("one")[3].at("file") == "film (2).bin");
    CHECK(mine.at("two")[4].at("folder") == true && house.there().at("one")[4].at("folder") == true);
    CHECK(mine.at("two")[3].at("bytes") == large.size() && house.there().at("one")[3].at("bytes") == large.size());
    std::puts("PASS a broken copy goes on, nothing half is ever on the desktop, and nothing there is replaced");

    // Between two attempts the sender tidies up. Only what the folder has now arrives.
    fs::create_directory(source / "Trip");
    for (const char *name : {"a.bin", "b.bin"}) std::ofstream(source / "Trip" / name, std::ios::binary) << std::string_view(large).substr(0, 20'000'000);
    house.breaks = house.passed + 30'000'000;
    house.run({{"to","two"},{"files",{narrow((source / "Trip").wstring())}}});
    house.deliver();
    house.breaks = -1;
    fs::rename(source / "Trip" / "a.bin", source / "Trip" / "c.bin");
    std::ofstream(source / "Trip" / "b.bin", std::ios::binary) << "new";
    house.deliver();
    std::set<std::string> trip;
    for (const auto &item : fs::recursive_directory_iterator(house.desktop / "Trip")) trip.insert(narrow(item.path().filename().wstring()));
    CHECK((trip == std::set<std::string>{"b.bin", "c.bin"}) && content(house.desktop / "Trip" / "b.bin") == "new");
    std::puts("PASS a folder that changed between two attempts arrives as it is now");
    house.run({{"to","two"},{"files",{narrow((source / "film.bin").wstring())}}});
    fs::remove(source / "film.bin");
    house.run({{"to","two"},{"text","after it"}});
    mine = house.deliver();
    CHECK(mine.at("two")[6].at("state") == "gone" && mine.at("two")[7].at("state") == "sent");
    std::puts("PASS a file that is gone doesn't hold up what comes after it");

    // One that nobody can read at the moment, a program, and a text.
    std::ofstream(source / "locked.txt") << "x";
    std::ofstream(source / "tool.exe") << "MZ";
    std::ofstream(source / "note.txt") << "n";
    {
        const Handle keeps(CreateFileW((source / "locked.txt").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(keeps.get() != INVALID_HANDLE_VALUE);
        house.run({{"to","two"},{"files",{narrow((source / "locked.txt").wstring()), narrow((source / "tool.exe").wstring()), narrow((source / "note.txt").wstring()), "C:/"}}});
        mine = house.deliver();
    }
    CHECK(mine.at("two").size() == 11 && mine.at("two")[8].at("state") == "failed" && mine.at("two")[9].at("state") == "sent" && mine.at("two")[10].at("state") == "sent");
    CHECK(fs::exists(house.desktop / "tool.exe") && !fs::exists(house.desktop / "locked.txt"));
    CHECK(content(house.desktop.wstring() + L"/tool.exe:Zone.Identifier").find("ZoneId=3") != std::string::npos && content(house.desktop.wstring() + L"/note.txt:Zone.Identifier").find("ZoneId=3") != std::string::npos);
    CHECK(std::distance(fs::directory_iterator(house.two / "arriving"), {}) <= 1);
    std::puts("PASS a file that can't be read holds up nothing, and Windows asks before it runs a program from there");

    const std::string id = "01234567-89AB-CDEF-0123-456789ABCDEF";
    nonsense(house, {{"id","..\\..\\x"},{"time",1},{"text","a"}});
    nonsense(house, {{"id",id},{"time",1},{"text",std::string(5000, 'x')}});
    for (const char *name : {"../up.txt", "a/b.txt", "C:\\x.txt", "CON", "x\xE2\x80\xAEgpj.exe", ""}) nonsense(house, {{"id",id},{"time",1},{"file",name}});
    nonsense(house, {{"id",id},{"time","soon"},{"text","a"}});
    CHECK(!house.there().contains("evil") && WaitForSingleObject(house.guest->process.get(), 0) == WAIT_TIMEOUT);
    std::puts("PASS nonsense leaves nothing behind");

    // Nobody can call a phone. It asks for what waits, and says which one it got last.
    const auto fetch = [](Talk &talk, const json &last) { talk.say({{"fetch",last}}); return talk.hear(); };
    const auto write = [&](const json &wish) {
        SetEnvironmentVariableW(L"CHUBBY_MESSAGES", house.two.c_str());
        const auto all = House::run(wish);
        SetEnvironmentVariableW(L"CHUBBY_MESSAGES", house.one.c_str());
        return all.at("phone");
    };
    write({{"to","phone"},{"files",{narrow(source.wstring())}}});
    write({{"to","phone"},{"text",text}});
    write({{"to","phone"},{"text","second"}});
    bool nothing = false;
    std::jthread stranger([&, id=house.there().at("phone")[1].at("id")] {
        auto talk = visit(house, "stranger");
        const auto start = GetTickCount64();
        nothing = fetch(talk, id).empty() && GetTickCount64() - start > 15000;
    });
    write({{"to","phone"},{"files",{narrow((source / "tool.exe").wstring())}}});
    // The folder comes first. The first try breaks in the middle.
    const auto take = [&](Talk &talk, const char *name) {
        CHECK(fetch(talk, "").at("file") == name);
        talk.say({{"ready",true}});
        CHECK(files::receive(talk, folder / "phone", name).at("skipped").empty());
        SetEnvironmentVariableW(L"CHUBBY_MESSAGES", house.two.c_str());
        const auto transferring = json::parse(Child(L"--show").line()).at("messages").at("phone")[0];
        SetEnvironmentVariableW(L"CHUBBY_MESSAGES", house.one.c_str());
        CHECK(transferring.at("transferred").get<uint64_t>() >= 4 && transferring.at("total") == 0);
    };
    { auto talk = visit(house, "phone"); CHECK(fetch(talk, "").at("file") == "source"); }
    { auto talk = visit(house, "phone"); take(talk, "source"); }
    CHECK(soon([&] { return house.there().at("phone")[0].value("tries", 0) == 1; }) && house.there().at("phone")[0].at("state") == "waiting");
    {
        auto talk = visit(house, "phone");
        take(talk, "source");
        talk.say({{"ok",true}});
        CHECK(content(folder / "phone" / "source" / "Holiday" / "Day 1" / "a.txt") == "sun" && content(folder / "phone" / "source" / "note.txt") == "n");
        CHECK(soon([&] { return house.there().at("phone")[0].at("state") == "sent"; }));
    }
    CHECK(!house.there().at("phone")[0].contains("transferred"));
    std::puts("PASS a phone fetches files and folders, again if that broke");
    const auto first = [&] { auto talk = visit(house, "phone"); return fetch(talk, ""); }();
    CHECK(first.at("text") == text && first.at("time").is_number() && house.there().at("phone")[1].at("state") == "waiting");
    auto phone = visit(house, "phone");
    CHECK(fetch(phone, "") == first);
    const auto told = house.told.load();
    const auto second = fetch(phone, first.at("id"));
    CHECK(second.at("text") == "second" && house.there().at("phone")[1].at("state") == "sent" && house.there().at("phone")[2].at("state") == "waiting" && house.told == told + 1);
    fs::remove(source / "tool.exe");
    std::jthread later([&] { Sleep(1000); write({{"to","phone"},{"text","third"}}); });
    const auto start = GetTickCount64();
    CHECK(fetch(phone, second.at("id")).at("text") == "third" && GetTickCount64() - start < 3000);
    later.join();
    stranger.join();
    CHECK(nothing && house.there().at("phone")[3].at("state") == "gone" && house.there().at("phone")[2].at("state") == "sent");
    std::puts("PASS a phone fetches what waits for it, in order, at once and without a loss, and nobody else gets it");

    mine = house.run({{"to","two"},{"remove",mine.at("two")[0].at("id")}});
    CHECK(mine.at("two").size() == 10 && house.run({{"to","two"},{"remove",true}}).at("two").empty() && house.there().at("one").size() == 9);
    std::puts("PASS removing only counts here");

    // A long time without the other PC, and then a file that something else has broken.
    json many = {{"two",json::array()}};
    for (int i = 0; i < 260; ++i) many["two"].push_back({{"id",std::to_string(i)},{"mine",true},{"time",i},{"text",std::to_string(i)},{"state",i % 10 ? "sent" : "waiting"}});
    std::ofstream(house.one / "messages.json") << many.dump();
    mine = house.run({{"to","two"},{"text","last"}});
    int waiting = 0;
    for (const auto &message : mine.at("two")) waiting += message.at("state") == "waiting";
    CHECK(mine.at("two").size() == 227 && waiting == 27 && mine.at("two")[0].at("text") == "0" && mine.at("two")[226].at("text") == "last");
    many = {{"phone",json::array()}};
    for (int i = 0; i < 250; ++i) many["phone"].push_back({{"id",std::to_string(i)},{"mine",true},{"time",i},{"text","x"},{"state","waiting"}});
    std::ofstream(house.two / "messages.json") << many.dump();
    phone.say({{"id",id},{"time",1},{"text","still there?"}});
    CHECK(phone.hear().at("ok") == true && house.there().at("phone").size() == 251);
    std::ofstream(house.one / "messages.json") << "{\"two\":[{";
    mine = house.run({{"to","two"},{"text","new"}});
    CHECK(mine.at("two").size() == 1 && content(house.one / "messages.broken") == "{\"two\":[{");
    std::puts("PASS what waits is never dropped and drops nothing that arrives, and a broken file is kept aside");

    const auto unseen = "01234567-89AB-CDEF-0123-456789ABCDE0";
    const auto legacy = "01234567-89AB-CDEF-0123-456789ABCDE1";
    const auto incoming = [](const std::string &number) -> json {
        return {{"id",number},{"time",1},{"text","hello"},{"state","received"},{"mine",false},{"seen",false}};
    };
    auto supported = incoming(id), arrivedLater = incoming(unseen);
    supported["receipts"] = arrivedLater["receipts"] = "push";
    std::ofstream(house.one / "messages.json") << json{{"two",{supported,arrivedLater,incoming(legacy)}}}.dump();
    std::ofstream(house.two / "messages.json") << json{{"one",{{{"id",id},{"state","sent"},{"mine",true}}}}}.dump();
    mine = house.run({{"to","two"},{"seen",{id,legacy}}});
    CHECK(mine.at("two")[0].at("seen") == true && mine.at("two")[0].at("pendingRead") == true);
    CHECK(mine.at("two")[1].at("seen") == false && mine.at("two")[2].at("seen") == true && !mine.at("two")[2].contains("pendingRead"));
    house.on = false;
    CHECK(house.deliver().at("two")[0].at("pendingRead") == true && !house.there().at("one")[0].contains("read"));
    {
        auto wrong = visit(house, "stranger");
        wrong.say({{"read",{id}}});
        CHECK(wrong.hear().at("readAck") == json::array({id}) && !house.there().at("one")[0].contains("read"));
    }
    house.on = true;
    CHECK(!house.deliver().at("two")[0].contains("pendingRead") && house.there().at("one")[0].at("read") == true);
    const auto toldRead = house.told.load();
    {
        auto retry = visit(house, "one");
        retry.say({{"read",{id}}});
        CHECK(retry.hear().at("readAck") == json::array({id}) && house.told == toldRead);
    }
    nonsense(house, {{"read",{"invalid"}}});
    std::puts("PASS exact Windows read receipts wait offline, acknowledge retries, and affect only their sender");

    const auto toPhone = write({{"to","phone"},{"text","for the phone"}})[0].at("id");
    phone.say({{"id",id},{"time",1},{"text","from the phone"},{"receipts","poll"}});
    CHECK(phone.hear().at("ok") == true);
    SetEnvironmentVariableW(L"CHUBBY_MESSAGES", house.two.c_str());
    const auto didRead = House::run({{"to","phone"},{"seen",{id}}});
    SetEnvironmentVariableW(L"CHUBBY_MESSAGES", house.one.c_str());
    CHECK(didRead.at("phone")[1].at("pendingRead") == true);
    CHECK(fetch(phone, "").at("id") == toPhone);  // A legacy fetch still gets its message and keeps the receipt queued.
    phone.say({{"fetch",toPhone},{"receipts","poll"},{"read",{toPhone}}});
    const auto exchange = phone.hear();
    CHECK(exchange.at("read") == json::array({id}) && exchange.at("readAck") == json::array({toPhone}));
    CHECK(house.there().at("phone")[0].at("read") == true && house.there().at("phone")[1].at("pendingRead") == true);
    auto reconnected = visit(house, "phone");
    reconnected.say({{"fetch",""},{"receipts","poll"},{"read",{toPhone}}});
    CHECK(reconnected.hear() == exchange);
    write({{"to","phone"},{"text","next"}});
    reconnected.say({{"fetch",""},{"receipts","poll"},{"readAck",{id}}});
    CHECK(reconnected.hear().at("text") == "next" && !house.there().at("phone")[1].contains("pendingRead"));
    std::puts("PASS phone polls deliver both directions of read receipts and retry after a lost acknowledgement");
    const std::array ratios{4.f, .43f, 2.3f, 1.f, 1.25f};
    for (size_t n = 2; n <= ratios.size(); ++n) {
        const auto cells = chubby::album(std::span(ratios).first(n));
        CHECK(cells.size() == n);
        float area = 0;
        for (const auto &cell : cells) {
            CHECK(cell[2] > 0 && cell[3] > 0 && cell[0] + cell[2] <= 1.0001f);
            area += cell[2] * cell[3];
        }
        CHECK(std::abs(area - cells.back()[1] - cells.back()[3]) < .0001f);
    }
    std::ofstream(source / "a.jpg") << "a";
    std::ofstream(source / "b.jpg") << "b";
    house.run({{"to","two"},{"files",{narrow((source / "a.jpg").wstring()), narrow((source / "b.jpg").wstring())}}});
    const auto sent = house.deliver().at("two");
    CHECK(sent.at(sent.size()-2).at("tiles").size() == 2);
    const auto received = house.there().at("one");
    CHECK(received.back().at("batch") == sent.back().at("batch") && received.at(received.size()-2).at("batch") == sent.back().at("batch"));
    std::puts("PASS a photo batch stays together on both PCs, with one transfer per file");
    return 0;
} catch (const std::exception &error) { std::printf("FAIL %s\n", error.what()); return 1; }
