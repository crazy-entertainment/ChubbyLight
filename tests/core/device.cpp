#include <winsock2.h>
#include "channels.h"
#include "desktop.h"
#include "encoder_choice.h"
#include "pointer.h"
#include "preview.h"
#include "transport.h"
#include "welcome.h"
#include "windows_service.h"
#include "host_options.h"
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <iostream>

using namespace chubby;
namespace fs = std::filesystem;

#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed: " #test); } while (0)

template<class Func>
void rejected(Func fn) {
  try { fn(); }
  catch (const std::exception &) { return; }
  throw std::runtime_error("Unexpected success");
}

struct Temp {
  fs::path dir = fs::temp_directory_path() / ("chubby-" + random_secret().substr(0, 16));
  Temp() { CHECK(fs::create_directory(dir)); }
  ~Temp() { std::error_code ec; fs::remove_all(dir, ec); }
};

static void storage_failure(bool pause);

// As the launcher does it. Removing a PC also replaces the invitation.
static Json replace_invitation(Device &pc, const std::string &remove = {}) {
  auto manage = [&](Json command) {
    command["revision"] = pc.hive_info().at("revision");
    command["password"] = "";
    return pc.manage(command);
  };
  if (!remove.empty()) manage({{"op","remove"},{"id",remove}});
  const auto reply = manage({{"op",remove.empty() ? "replace" : "copy"}});
  if (remove.empty()) manage({{"op","published"},{"ticket",reply.at("ticket")}});
  return parse_record(reply.at("invitation").get<std::string>());
}

// Two PCs of one Hive that have just heard from each other.
struct Pair {
  Temp temp;
  Device owner{temp.dir / "owner"}, guest{temp.dir / "guest"};
  Pair() {
    const auto file = owner.prepare();
    CHECK(owner.activate(file) && !guest.activate(file));
    guest.complete_join(owner.id(), owner.handle(guest.identity(), guest.join_request(owner.id())));
    CHECK(owner.rule("") == "ask" && guest.rule("") == "ask");
    for (auto pc : {&owner, &guest}) pc->set_rule("", "instant", "");
    sync();
  }
  void sync() { guest.reconcile(owner.id(), owner.handle(guest.identity(), guest.synchronize(owner.id()))); }
};

// Stands in for ChubbyHost.exe: opens the same ports and reads the same pipe, but captures nothing.
// It takes as many milliseconds to let go of a screen as the file "stubborn" says, and notes every start in "starts".
static int stand_in_host(const fs::path &settings) {
  const auto input = GetStdHandle(STD_INPUT_HANDLE);
  HANDLE status;
  CaptureTarget target;
  DWORD count = 0;
  if (!ReadFile(input, &status, sizeof(status), &count, nullptr) || !ReadFile(input, &target, sizeof(target), &count, nullptr)) return 1;
  const auto folder = settings.parent_path() / "credentials";
  fs::create_directories(folder);
  int port = 0;
  std::ifstream file(settings);
  for (std::string line; std::getline(file, line);) if (line.starts_with("port = ")) port = std::stoi(line.substr(7));
  std::ofstream(folder / "cacert.pem") << "stand-in";
  WSADATA data;
  if (WSAStartup(MAKEWORD(2,2), &data)) return 1;
  for (const int offset : {-5, 21}) {
    const auto listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<u_short>(port + offset));
    if (bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) || listen(listener, 1)) return 1;
  }
  std::ofstream("starts", std::ios::app) << GetCurrentProcessId() << "\n";
  std::string lines;
  char buffer[4096];
  while (ReadFile(input, buffer, sizeof(buffer), &count, nullptr) && count) {
    lines.append(buffer, count);
    for (auto end = lines.find('\n'); end != lines.npos; end = lines.find('\n')) {
      const auto line = lines.substr(0, end);
      lines.erase(0, end + 1);
      if (line.starts_with("CT1 ")) std::ofstream("screens", std::ios::app) << line.substr(4) << "\n";
      if (line == "END") std::ofstream("ends", std::ios::app) << "end\n";
      else if (!line.starts_with("CL1 ") || line.find(' ', 4) != line.npos) continue;
      int delay = 0;
      std::ifstream("stubborn") >> delay;
      Sleep(delay);
      WriteFile(status, Worker::released.data(), DWORD(Worker::released.size()), &count, nullptr);
    }
  }
  return 0;
}

// Stands in for the program of a feature that makes screens, without touching any. The file "answer" beside it holds what it
// says, and the file "crash" makes it end badly. It notes what it was asked.
static int stand_in_feature(const fs::path &folder) {
  std::string line;
  char next = 0;
  DWORD count = 0;
  while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), &next, 1, &count, nullptr) && count && next != '\n') line += next;
  std::ofstream(folder / "asked", std::ios::app) << line << "\n";
  for (int i = 0; i < 500 && fs::exists(folder / "wait"); ++i) Sleep(10);
  Json answer;
  std::ifstream(folder / "answer") >> answer;
  const auto text = answer.dump() + "\n";
  WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text.data(), DWORD(text.size()), &count, nullptr);
  return fs::exists(folder / "crash") ? 1 : 0;
}

static std::vector<int> starts(const fs::path &app) {
  std::vector<int> list;
  std::ifstream file(app / "features" / "Host" / "starts");
  for (int id; file >> id;) list.push_back(id);
  return list;
}

static bool alive(int id) {
  const chubby::LocalHandle process(OpenProcess(SYNCHRONIZE, FALSE, DWORD(id)));
  return process && WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT;
}

template<class Test> static bool soon(Test test, int seconds = 5) {
  for (int i = 0; i < seconds * 50; ++i, Sleep(20)) if (test()) return true;
  return false;
}

static fs::path stand_in_app(const Pair &pcs) {
  const auto app = pcs.temp.dir / "app";
  fs::create_directories(app / "features" / "Host");
  wchar_t self[32768];
  CHECK(GetModuleFileNameW(nullptr, self, 32768));
  fs::copy_file(self, app / "features" / "Host" / "ChubbyHost.exe");
  return app;
}

static Features stand_in_features(const fs::path &folder) {
  fs::create_directories(folder);
  wchar_t self[32768];
  CHECK(GetModuleFileNameW(nullptr, self, 32768));
  fs::copy_file(self, folder / "Remote.exe");
  Features features;
  features.add(folder / "Remote.exe", {"SCREENS"});
  features.add_engine("Host", folder / "Host" / "ChubbyHost.exe");
  return features;
}
static const Features none;
// This PC only shares, with a stand-in for the host.
static Features hosting(const fs::path &app) {
  Features features;
  features.add_engine("Host", app / "features" / "Host" / "ChubbyHost.exe");
  return features;
}
// Shows more than one picture. The watched PC only needs to know that it was ticked.
static const auto several = "Multiple screens";
static const Features with_several = [] {
  Features features;
  features.add("Multiple screens.dll");
  features.add_engine("Host", "ChubbyHost.exe");
  return features;
}();

static Json order(unsigned width = 1920, unsigned height = 1080, unsigned fps = 60) {
  return {{"feature","Remote"},{"width",width},{"height",height},{"fps",fps}};
}

// Asks like a viewer until the host is ready for its picture.
static bool opens(DesktopHost &host, const Pair &pcs, const std::string &cert, const std::string &screen = {}, bool again = false) {
  Json open = {{"op","open"},{"certificate",cert}};
  if (!screen.empty()) open["screen"] = screen;
  if (again) open["again"] = true;
  auto reply = host.handle(pcs.guest.identity(), open);
  for (int i = 0; i < 250 && reply.at("ok") == true && reply.at("ready") == false; ++i) {
    Sleep(50);
    reply = host.handle(pcs.guest.identity(), {{"op","poll"},{"certificate",cert}});
  }
  return reply.at("ok") == true && reply.at("ready") == true;
}

static void ending_a_session() {
  using namespace std::chrono_literals;
  Pair pcs;
  const auto app = stand_in_app(pcs);
  std::ofstream(app / "features" / "Host" / "stubborn") << 2000;
  const auto engine = hosting(app);
  DesktopHost host(pcs.owner, engine, "127.0.0.1", [] { return DesktopHost::Desktop::ready; });
  auto ready = [&](const std::string &cert) { return opens(host, pcs, cert); };
  CHECK(ready(digest("one")));
  // A host that takes its time to close must not hold up the launcher or another PC.
  const auto start = std::chrono::steady_clock::now();
  std::jthread ending([&] { host.disconnect(); });
  std::this_thread::sleep_for(50ms);
  CHECK(!host.viewers());
  const auto waited = std::chrono::steady_clock::now() - start;
  std::printf("answered %lld ms after the end of a session\n", std::chrono::duration_cast<std::chrono::milliseconds>(waited).count());
  CHECK(waited < 500ms);
  // The next viewer waits until the host has let go of the screen, then gets the same one.
  CHECK(ready(digest("two")) && starts(app).size() == 1);
  CHECK(fs::exists(app / "features" / "Host" / "ends"));
  std::puts("PASS a slow host never blocks the service and serves the next viewer");
  // One that hangs is replaced.
  std::ofstream(app / "features" / "Host" / "stubborn") << 20000;
  host.disconnect();
  pcs.sync();
  CHECK(ready(digest("three")) && starts(app).size() == 2 && !alive(starts(app).front()));
  std::puts("PASS a host that hangs is replaced");
}

// As in Sunshine, the host runs before anyone connects.
static void staying_ready() {
  Pair pcs;
  const auto app = stand_in_app(pcs);
  int last = 0;
  {
    const auto engine = hosting(app);
  DesktopHost host(pcs.owner, engine, "127.0.0.1", [] { return DesktopHost::Desktop::ready; });
    CHECK(soon([&] { return starts(app).size() == 1; }) && !host.viewers());
    const int first = starts(app).front();
    for (const auto name : {"one", "two"}) {
      CHECK(opens(host, pcs, digest(name)));
      CHECK(host.handle(pcs.guest.identity(), {{"op","close"},{"certificate",digest(name)}}).at("ok") == true);
    }
    CHECK(starts(app).size() == 1 && alive(first));
    std::puts("PASS one host serves viewers one after the other");
    // Each session names its screen. The host must never fall back to the main one or keep the previous one.
    const auto screens = host.handle(pcs.guest.identity(), pcs.guest.synchronize(pcs.owner.id())).at("screens");
    std::vector<std::string> wanted;
    for (const auto &screen : screens) {
      const auto id = screen.at("id").get<std::string>();
      CHECK(opens(host, pcs, digest("on " + id), id));
      CHECK(host.handle(pcs.guest.identity(), {{"op","close"},{"certificate",digest("on " + id)}}).at("ok") == true);
      wanted.push_back(id);
    }
    std::ifstream file(app / "features" / "Host" / "screens");
    std::vector<std::string> named;
    for (std::string line; std::getline(file, line);) {
      CaptureTarget target;
      CHECK(line.size() == 2 * sizeof(target));
      for (size_t i = 0; i < sizeof(target); ++i)
        reinterpret_cast<unsigned char *>(&target)[i] = static_cast<unsigned char>(std::stoi(line.substr(2 * i, 2), nullptr, 16));
      const std::wstring_view path(target.monitor);
      named.push_back(digest({reinterpret_cast<const char *>(path.data()), path.size() * sizeof(wchar_t)}));
    }
    // "one" and "two" above asked for the main screen.
    CHECK(named.size() == 2 + wanted.size() && std::equal(wanted.begin(), wanted.end(), named.begin() + 2));
    std::printf("PASS each session names its own screen (%zu screens)\n", wanted.size());
    pcs.owner.pause(true);
    host.disconnect();
    CHECK(soon([&] { return !alive(first); }));
    Sleep(1500);
    CHECK(starts(app).size() == 1);
    pcs.owner.pause(false);
    CHECK(soon([&] { return starts(app).size() == 2; }));
    std::puts("PASS pausing hosting closes the host and resuming brings it back");
    auto options = pcs.owner.host_options();
    options["encoder"] = "software";
    pcs.owner.set_host_options(options);
    CHECK(soon([&] { return starts(app).size() == 3 && !alive(starts(app)[1]); }));
    std::puts("PASS changed picture settings restart an idle host");
    pcs.sync();
    CHECK(opens(host, pcs, digest("three")));
    CHECK(host.handle(pcs.guest.identity(), {{"op","close"},{"certificate",digest("three")}}).at("ok") == true);
    // A stream failed before its first picture. The second attempt gets a new host, which tests the graphics card again.
    last = starts(app).back();
    CHECK(opens(host, pcs, digest("retry"), {}, true) && starts(app).size() == 4 && !alive(last));
    CHECK(host.handle(pcs.guest.identity(), {{"op","close"},{"certificate",digest("retry")}}).at("ok") == true);
    CHECK(opens(host, pcs, digest("later")) && starts(app).size() == 4);
    CHECK(host.handle(pcs.guest.identity(), {{"op","close"},{"certificate",digest("later")}}).at("ok") == true);
    std::puts("PASS a second attempt gets a new host, and the one after that uses it again");
    last = starts(app).back();
    const chubby::LocalHandle process(OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(last)));
    CHECK(process && TerminateProcess(process.get(), 1) && soon([&] { return starts(app).size() == 5; }));
    std::puts("PASS a crashed host starts again");
    last = starts(app).back();
    CHECK(alive(last));
  }
  CHECK(!alive(last));
  std::puts("PASS the host ends with the service");
}

static void abandoned_prompt() {
  Pair pcs;
  const auto engine = hosting("app");
  DesktopHost host(pcs.owner, engine, "", [] { return DesktopHost::Desktop::ready; });
  auto send = [&](const char *op, const std::string &cert) {
    return host.handle(pcs.guest.identity(), {{"op",op},{"certificate",cert}});
  };
  for (const auto rule : {"ask", "pin"}) {
    host.set_rule("", rule, "");
    const auto lost = digest(std::string("lost ") + rule), fresh = digest(std::string("fresh ") + rule);
    CHECK(send("open", lost).at("challenge") == rule);
    // The other PC crashed or lost its network and asks again.
    CHECK(send("open", fresh).value("challenge", "") == rule);
    CHECK(pcs.owner.prompts().size() == 1 && pcs.owner.prompts().front().certificate == fresh);
    CHECK(send("poll", lost).at("ok") == false && pcs.owner.prompts().front().certificate == fresh);
  }
  std::puts("PASS a new request replaces the same PC's abandoned one");
}

// Who encodes, second by second. The first numbers are from real renders.
static void encoder_choice() {
  using Second = EncoderChoice::Second;
  const Second fine{60, 60, 0, 0}, render{58, 58, 20, 45}, helped{60, 60, 0, 60}, light{60, 60, 1, 45};
  const Second game{40, 40, 40, 0}, recorded{40, 40, 40, 20}, playing{40, 40, 40, 60, true}, still{30, 0, 0, 90};
  const auto after = [](EncoderChoice &choice, const Second &now, int seconds) { bool processor = false; while (seconds--) processor = choice.update(now); return processor; };
  const auto once = [&](const Second &now) { EncoderChoice choice; return after(choice, now, 600); };
  // Even the lowest thresholds must let the card take over again at zero load.
  for (int use : {1, 2}) {
    EncoderChoice choice({5, use, 1, 2});
    CHECK(choice.update(render) && choice.update(fine) && !choice.update(fine));
  }
  // A game may be as slow as it wants, also while something records it or renders beside it. A still picture and a render that takes nothing away change nothing.
  for (const auto &now : {fine, game, recorded, playing, still, light}) CHECK(!once(now));
  {
    EncoderChoice choice;
    CHECK(!after(choice, render, 4) && after(choice, render, 1) && after(choice, helped, 600));
    CHECK(after(choice, fine, 9) && after(choice, helped, 1) && after(choice, fine, 9) && !after(choice, fine, 1));
    CHECK(!after(choice, fine, 60) && after(choice, render, 5));
  }
  {
    // A game that is recorded, after the render or beside it.
    EncoderChoice choice;
    CHECK(after(choice, render, 5) && after(choice, {60, 60, 0, 60, true}, 60) && after(choice, {60, 60, 0, 20, true}, 9) && !after(choice, {60, 60, 0, 20, true}, 1));
    CHECK(!after(choice, recorded, 600));
  }
  {
    // Every program wants something. The processor needs its time as well, but less than the card.
    EncoderChoice choice;
    CHECK(after(choice, {22, 22, 22, 90}, 5) && after(choice, {58, 58, 30, 90}, 600));
  }
  {
    // Someone patient, and someone who only minds the worst.
    EncoderChoice patient({5, 30, 30, 60}), hard({30, 50, 5, 20});
    CHECK(!after(patient, render, 29) && after(patient, render, 1) && after(patient, fine, 59) && !after(patient, fine, 1));
    CHECK(!after(hard, render, 600) && after(hard, {40, 40, 20, 80}, 5));
  }
  {
    // A short trouble now and then isn't a render.
    EncoderChoice choice;
    for (int i = 0; i < 100; ++i) CHECK(!after(choice, render, 2) && !after(choice, fine, 3));
  }
  for (const auto &bad : {Second{60, 60, 30, 60}, Second{0, 0, 0, 60}}) {
    // The processor can't do it. It isn't asked again before that render is over.
    EncoderChoice choice;
    CHECK(after(choice, render, 5) && after(choice, bad, 2) && !after(choice, bad, 1) && !after(choice, render, 600));
    CHECK(!after(choice, fine, 20) && after(choice, render, 5));
  }
}

// The values are what Windows reported on a PC with one screen while real games ran there.
static void game_pointer() {
  const RECT screen{0, 0, 1920, 1080}, spot{960, 540, 960, 540};
  const auto game = HWND(1), other = HWND(2);
  Pointer still;  // Hidden in a fullscreen window, and nothing else. A video, or text typed into a fullscreen browser.
  still.hidden = true;
  still.at = {700, 300};
  still.clip = still.desktop = still.window = still.monitor = screen;
  still.front = game;
  auto once = [](Pointer now) { return GamePointer().update(now); };
  auto with = [&](auto change) { auto now = still; change(now); return now; };
  CHECK(!once(still));
  CHECK(!once(with([](Pointer &p) { p.window = {200, 100, 1400, 900}; p.at = {800, 500}; p.captured = true; })));  // Typing with an open list.
  CHECK(!once(with([](Pointer &p) { p.captured = p.pressed = true; })));  // Pulling a slider that hides the pointer.
  CHECK(!once(with([](Pointer &p) { p.hidden = false; p.captured = true; p.at = {960, 540}; })));  // A game's menu.

  const auto locked = with([&](Pointer &p) { p.clip = spot; });
  const auto taking = with([](Pointer &p) { p.captured = true; p.window.bottom = 1082; });  // Godot is two lines taller.
  const auto middle = with([](Pointer &p) { p.at = {960, 540}; });
  CHECK(once(locked) && once(taking) && once(middle));
  CHECK(once(with([](Pointer &p) { p.desktop.right = 4640; })));  // The same area on a PC with several screens.

  // It stays a game while it runs, also between two movements or with a button held. A menu or another program ends it.
  GamePointer pointer;
  CHECK(pointer.update(middle) && pointer.update(with([](Pointer &p) { p.at = {973, 551}; p.pressed = true; })) && pointer.update(still));
  CHECK(!pointer.update(with([](Pointer &p) { p.hidden = false; })) && !pointer.update(still));
  CHECK(pointer.update(taking) && !pointer.update(with([&](Pointer &p) { p.front = other; })) && !pointer.update(still));
  std::puts("PASS a game that holds the pointer is noticed, typing and fullscreen video are not");

  // For the moment until its viewer knows of a game, a position becomes a movement, without losing anything on the way.
  Movements movements;
  const auto start = std::chrono::steady_clock::now();
  const auto at = [&](const char *viewer, float x, float y, int ms, bool playing = true, float width = 1920, float height = 1080) {
    return movements.since(viewer, x, y, width, height, playing, start + std::chrono::milliseconds(ms));
  };
  using Step = std::optional<std::pair<int, int>>;
  const auto step = [](int x, int y) { return Step(std::pair{x, y}); };
  const char *one = "one", *two = "two";
  CHECK(at(one, 1500, 900, 0, false) == Step() && at(two, 10, 10, 1, false) == Step() && at(one, 1510, 900, 2, false) == Step());
  CHECK(at(one, 1513, 896, 5) == step(3, -4) && at(two, 12, 10, 6) == step(2, 0));
  int sum = 0;
  for (int i = 1; i <= 30; ++i) sum += at(one, 1513 + i * 0.4f, 896, 5 + i)->first;
  CHECK(sum == 12);
  CHECK(at(one, -1535, -900, 40, true, -1920, -1080) == step(10, 4));  // The same direction while a button is held on several screens.
  CHECK(at(one, 101, 101, 50, true, 960) == step(0, 0) && at(one, 102, 101, 51, true, 960) == step(1, 0));  // A window that was made smaller.
  CHECK(at(one, 500, 500, 2100, true, 960) == Step() && at(two, 700, 10, 2101) == Step());  // From here on they mean it.
  CHECK(at(one, 510, 500, 2110, false, 960) == Step() && at(one, 512, 500, 2120, true, 960) == step(2, 0));  // The next game.
  if (POINT now{}; GetCursorPos(&now)) {
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof(monitor);
    CHECK(GetMonitorInfoW(MonitorFromPoint(now, MONITOR_DEFAULTTONEAREST), &monitor) && !pointer_on(L"another"));
    if (const auto part = pointer_on(monitor.szDevice)) CHECK(part->first >= 0 && part->first <= 65535 && part->second >= 0 && part->second <= 65535);
  }
  std::puts("PASS a position becomes a movement, and only on its own screen the pointer has a place");
}

static void refused_features() {
  {
    Pair pcs;
    const auto folder = pcs.temp.dir / "features";
    const auto features = stand_in_features(folder);
    std::ofstream(folder / "answer") << R"({"reason":"driver"})";
    std::ofstream(folder / "wait") << "yes";
    DesktopHost host(pcs.owner, features, "10.0.0.1", [] { return DesktopHost::Desktop::ready; });
    const auto cert = digest("cancel");
    CHECK(host.handle(pcs.guest.identity(), {{"op","open"},{"certificate",cert},{"screens",{order()}}}).at("ok") == true);
    CHECK(soon([&] { return fs::exists(folder / "asked"); }));
    CHECK(host.handle(pcs.guest.identity(), {{"op","close"},{"certificate",cert}}).at("ok") == true);
    auto offer = [&] { return host.handle(pcs.guest.identity(), pcs.guest.synchronize(pcs.owner.id())); };
    const auto during = offer();
    CHECK(during.value("screensChanging", false) && !during.contains("screens"));
    fs::remove(folder / "wait");
    CHECK(soon([&] { return offer().contains("screens"); }));
    std::puts("PASS cancelling during display creation keeps temporary screens out of the picker");
  }
  // Neither feature was ticked in Setup.
  {
    Pair pcs;
    const auto features = stand_in_features(pcs.temp.dir / "features");
    const auto engine = hosting("app");
    DesktopHost host(pcs.owner, engine, "", [] { return DesktopHost::Desktop::ready; });
    auto send = [&](const char *name, const Json &screens) {
      return host.handle(pcs.guest.identity(), {{"op","open"},{"certificate",digest(name)},{"screens",screens}});
    };
    const auto monitors = active_screens();
    CHECK(!monitors.empty());
    const Json two = {monitors.front().id, monitors.size() > 1 ? monitors[1].id : digest("another")};
    CHECK(send("two", two) == Json({{"ok",false}}));
    const Json shown = {{"op","open"},{"certificate",digest("shown")},{"screens",two},{"shown",several}};
    const Json missing = {{"ok",false},{"feature",several},{"reason","missing"}};
    CHECK(host.handle(pcs.guest.identity(), shown) == missing);
    CHECK(send("remote", Json::array({order()})) == Json({{"ok",false},{"feature","Remote"},{"reason","missing"}}));
    CHECK(send("both", Json::array({monitors.front().id, order()})) == Json({{"ok",false}}));
    CHECK(!host.viewers() && send("one", Json::array({monitors.front().id})).at("ok") == true && host.viewers() == 1);
    CHECK(host.handle(pcs.guest.identity(), shown) == missing && host.viewers() == 1);
    // Another feature doesn't stand in for it.
    DesktopHost other(pcs.owner, features, "", [] { return DesktopHost::Desktop::ready; });
    CHECK(other.handle(pcs.guest.identity(), shown) == missing);
    auto wrong = shown;
    wrong["shown"] = "Remote";
    CHECK(other.handle(pcs.guest.identity(), wrong).at("reason") == "missing" && !other.viewers());
  }
  std::puts("PASS a PC refuses several screens and Remote if they were not ticked, and says why");
  // It was ticked, but its program can't do it right now.
  Pair pcs;
  const auto folder = pcs.temp.dir / "features";
  const auto features = stand_in_features(folder);
  std::ofstream(folder / "answer") << R"({"reason":"driver"})";
  // Not on loopback, where a request for screens is refused. No host ever starts here.
  DesktopHost host(pcs.owner, features, "10.0.0.1", [] { return DesktopHost::Desktop::ready; });
  Json reply = host.handle(pcs.guest.identity(), {{"op","open"},{"certificate",digest("remote")},{"screens",{order(1280, 720, 120)}}});
  CHECK(reply.at("ok") == true && reply.at("ready") == false);
  CHECK(soon([&] {
    reply = host.handle(pcs.guest.identity(), {{"op","poll"},{"certificate",digest("remote")}});
    return reply.at("ok") == false;
  }));
  CHECK(reply == Json({{"ok",false},{"feature","Remote"},{"reason","driver"}}) && !host.viewers());
  std::ifstream asked(folder / "asked");
  std::string line, last;
  while (std::getline(asked, line)) last = line;
  CHECK(Json::parse(last) == Json({{"beside",false},{"orders",{order(1280, 720, 120)}}}));
  std::puts("PASS a feature that can't start gives its reason to the PC that asked");
  // It made a screen that Windows doesn't show, and then crashes. Whatever goes wrong from there on is still about this feature.
  std::ofstream(folder / "crash") << "yes";
  std::ofstream(folder / "answer") << R"({"screens":[{"adapter":[1,2],"id":3,"name":"Virtual display 1"}]})";
  CHECK(soon([&] {
    return host.handle(pcs.guest.identity(), {{"op","open"},{"certificate",digest("later")},{"screens",Json::array({order()})}}).at("ok") == true;
  }));
  CHECK(soon([&] {
    reply = host.handle(pcs.guest.identity(), {{"op","poll"},{"certificate",digest("later")}});
    return reply.at("ok") == false;
  }));
  CHECK(reply == Json({{"ok",false},{"feature","Remote"},{"reason","failed"}}) && !host.viewers());
  std::puts("PASS a feature that fails after it made its screens is named as well");
  CHECK(soon([&] {
    std::ifstream file(folder / "asked");
    while (std::getline(file, line)) last = line;
    return Json::parse(last) == Json({{"beside",false},{"orders",Json::array()}});
  }));
  std::puts("PASS after a crash it is asked once more to take its screens away");
}

static void unchecked_features() {
  Temp temp;
  fs::create_directories(temp.dir / "features");
  std::ofstream(temp.dir / "features" / "Remote.exe") << "anything";
  auto unusable = [&] {
    const Features features(temp.dir);
    return features.usable().empty() && features.damaged() == std::vector<std::string>{"Remote"};
  };
  CHECK(unusable());  // Nobody can check it.
  wchar_t self[32768];
  CHECK(GetModuleFileNameW(nullptr, self, 32768));
  fs::copy_file(self, temp.dir / "Runner.exe");
  CHECK(unusable());  // The check itself fails.
  fs::remove_all(temp.dir / "features");
  const Features base(temp.dir);
  CHECK(base.usable().empty() && base.damaged().empty());
  std::puts("PASS features that could not be checked stay off and are reported");
}

static void second_attempt() {
  Pair pcs;
  const auto app = stand_in_app(pcs);
  const auto engine = hosting(app);
  DesktopHost host(pcs.owner, engine, "127.0.0.1", [] { return DesktopHost::Desktop::ready; });
  auto send = [&](Json body) { return host.handle(pcs.guest.identity(), body); };
  auto again = [&](const std::string &cert, const Json &more = Json::object()) {
    Json body = {{"op","open"},{"certificate",cert},{"again",true}};
    body.update(more);
    return send(body);
  };
  // Someone at the PC approves, and the stream fails before its first picture.
  auto fail_first = [&](const std::string &cert) {
    CHECK(soon([&] { return send({{"op","open"},{"certificate",cert}}).value("challenge", "") == "ask"; }));
    CHECK(pcs.owner.answer({pcs.guest.id(),cert,"open"}, true));
    CHECK(soon([&] { return send({{"op","poll"},{"certificate",cert}}).value("ready", false); }, 10));
    CHECK(send({{"op","close"},{"certificate",cert}}).at("ok") == true);
  };
  host.set_rule("", "ask", "");
  CHECK(again(digest("stranger")).at("ok") == false && pcs.owner.prompts().empty());
  fail_first(digest("first"));
  const auto old = starts(app).back();
  CHECK(again(digest("other"), {{"screen",digest("another screen")}}).at("ok") == false);
  CHECK(opens(host, pcs, digest("second"), {}, true) && pcs.owner.prompts().empty() && starts(app).back() != old);
  CHECK(send({{"op","close"},{"certificate",digest("second")}}).at("ok") == true);
  CHECK(again(digest("third")).at("ok") == false && pcs.owner.prompts().empty());
  std::puts("PASS a second attempt needs no second approval, gets a new host and works only once");
  fail_first(digest("fourth"));
  host.disconnect();
  CHECK(again(digest("fifth")).at("ok") == false && !host.viewers());
  fail_first(digest("sixth"));
  host.set_rule(pcs.guest.id(), "pin", "");
  CHECK(again(digest("seventh")).at("ok") == false && !host.viewers());
  std::puts("PASS stopping or a new rule leaves no second attempt");
  host.set_rule(pcs.guest.id(), "instant", "");
  pcs.sync();
  CHECK(!host.watched_by(pcs.guest.id()) && opens(host, pcs, digest("lost")));
  const auto ends = app / "features" / "Host" / "ends";
  fs::remove(ends);
  host.disconnect(DesktopHost::End::lost);
  CHECK(opens(host, pcs, digest("last")) && host.watched_by(pcs.guest.id()));
  CHECK(!fs::exists(ends) && !host.watched_by(pcs.owner.id()));
  CHECK(!host.shared_screen(pcs.guest.id(), digest("last")).empty());
  CHECK(host.shared_screen(pcs.owner.id(), digest("last")).empty());
  CHECK(host.shared_screen(pcs.guest.id(), digest("lost")).empty());
  // Windows shuts down. The viewer learns why, and nobody can connect until Windows changes its mind.
  host.farewell(true);
  const Json leaving = {{"ok",false},{"shuttingDown",true}};
  CHECK(!host.viewers() && send({{"op","renew"},{"certificate",digest("last")}}) == leaving);
  CHECK(send({{"op","close"},{"certificate",digest("last")}}) == leaving);
  CHECK(send({{"op","open"},{"certificate",digest("late")}}) == leaving);
  host.farewell(false);
  CHECK(soon([&] { return opens(host, pcs, digest("back")); }));
  CHECK(fs::exists(ends));
  std::puts("PASS only a deliberate shutdown signals a clean end");
}

static void preview_validation() {
  auto screens = Json::array();
  Json reply = {{"ok",true},{"images",Json::object()}};
  const auto id = digest("0");
  screens.push_back({{"id",id}});
  auto &image = reply["images"][id];
  image = {{"w",4u},{"h",1u},{"pixels",std::string(16, 'A')}};
  const auto url = preview_images(reply, screens, PreviewSize::tile).at(id).get<std::string>();
  CHECK(url.starts_with("data:image/bmp;base64,Qk1C") && url.size() == 22 + 72 + 16);
  for (const auto size : {PreviewSize::tile, PreviewSize::monitors, PreviewSize::opening}) {
    image = {{"w",16u},{"h",9u},{"pixels",std::string(16 * 9 * 4, 'A')}};
    CHECK(preview_images(reply, screens, size, true).size() == 1);
    image = {{"w",20u},{"h",9u},{"pixels",std::string(20 * 9 * 4, 'A')}};
    rejected([&] { preview_images(reply, screens, size, true); });
  }
  image = {{"w",4u},{"h",1u}};
  image["pixels"] = std::string(15, 'A');
  rejected([&] { preview_images(reply, screens, PreviewSize::tile); });
  image["pixels"] = std::string(15, 'A') + '=';
  rejected([&] { preview_images(reply, screens, PreviewSize::tile); });
  image["w"] = 0x100000004ULL;
  image["pixels"] = std::string(16, 'A');
  rejected([&] { preview_images(reply, screens, PreviewSize::tile); });
  image = {{"w",640u},{"h",360u},{"pixels",std::string(640 * 360 * 4, 'A')}};
  CHECK(preview_images(reply, screens, PreviewSize::monitors).size() == 1);
  // Only the one picture that a stream opens from may be larger.
  image = {{"w",1168u},{"h",656u},{"pixels",std::string(1168 * 656 * 4, 'A')}};
  rejected([&] { preview_images(reply, screens, PreviewSize::tile); });
  rejected([&] { preview_images(reply, screens, PreviewSize::monitors); });
  CHECK(preview_images(reply, screens, PreviewSize::opening).size() == 1);
  image = {{"w",1168u},{"h",660u},{"pixels",std::string(1168 * 660 * 4, 'A')}};
  rejected([&] { preview_images(reply, screens, PreviewSize::opening); });
  image = {{"w",640u},{"h",360u},{"pixels",std::string(640 * 360 * 4, 'A')}};
  reply["images"][digest("other")] = image;
  rejected([&] { preview_images(reply, screens, PreviewSize::monitors); });

  // Fill all 32 slots with exactly the largest allowed payload per screen.
  screens.clear();
  reply["images"].clear();
  for (int i = 0; i < 32; ++i) {
    const auto key = digest(std::to_string(i));
    screens.push_back({{"id",key}});
    reply["images"][key] = {{"w",200u},{"h",120u},{"pixels",std::string(200 * 120 * 4, 'A')}};
  }
  Json status = {{"id",id},{"all",true},{"images",preview_images(reply, screens, PreviewSize::monitors)}};
  CHECK(status.at("images").size() == 32);
  CHECK(reply.dump().size() <= 3 * 1024 * 1024 && status.dump().size() <= 3 * 1024 * 1024);
  reply["images"][id] = {{"w",200u},{"h",121u},{"pixels",std::string(200 * 121 * 4, 'A')}};
  rejected([&] { preview_images(reply, screens, PreviewSize::monitors); });
}

static void display_admission() {
  Temp temp;
  Device owner(temp.dir / "host"), guest(temp.dir / "guest");
  auto file = owner.prepare();
  CHECK(owner.activate(file) && !guest.activate(file));
  guest.complete_join(owner.id(), owner.handle(guest.identity(), guest.join_request(owner.id())));
  guest.reconcile(owner.id(), owner.handle(guest.identity(), guest.synchronize(owner.id())));
  // No bound interface or engine. Exercise admission without changing this PC's displays.
  owner.set_rule("", "instant", "");
  DesktopHost host(owner, with_several, "", [] { return DesktopHost::Desktop::ready; });
  auto request = [&](const Json &body) { return host.handle(guest.identity(), body); };
  const auto sync = guest.synchronize(owner.id());
  const auto screens = request(sync).at("screens");
  CHECK(!screens.empty());
  CHECK(!request(sync).contains("images"));
  CHECK(owner.preview_epoch(guest.id()) && !owner.preview_epoch(digest("unknown")));
  owner.set_preview_mode("hide");
  CHECK(!owner.preview_epoch(guest.id()) && owner.stream_epoch(guest.id()) && owner.allowed(guest.id()));
  rejected([&] { owner.set_preview_mode("unsupported"); });
  CHECK(owner.preview_mode() == "hide");
  owner.set_preview_mode("blur");
  CHECK(owner.preview_epoch(guest.id()) && owner.preview_mode() == "blur");
  owner.set_preview_mode("normal");
  CHECK(request({{"op","preview"},{"all",true}}).at("ok") == false); // No bound interface.
  CHECK(request({{"op","preview"},{"all",1}}).at("ok") == false);
  CHECK(request({{"op","preview"},{"all",false},{"screen",digest("any")}}).at("ok") == false);
  CHECK(request({{"op","preview"},{"all",false},{"screen",digest("any")},{"more",1}}).at("ok") == false);
  host.set_rule("", "ask", "");
  CHECK(!owner.preview_epoch(guest.id()) && owner.stream_epoch(guest.id()));
  host.set_rule(guest.id(), "instant", "");
  CHECK(owner.preview_epoch(guest.id()));
  for (const auto mode : {"ask","pin","block","password"}) {
    host.set_rule(guest.id(), mode, std::string_view(mode) == "password" ? "test-password" : "");
    CHECK(!owner.preview_epoch(guest.id()) && owner.prompts().empty());
  }
  host.set_rule("", "instant", "");
  host.set_rule(guest.id(), "default", "");
  CHECK(owner.pause_hosting(1) && !owner.preview_epoch(guest.id()));
  CHECK(owner.pause_hosting(0) && owner.preview_epoch(guest.id()));
  const auto quick = digest("quick"), main = digest("main");
  CHECK(request({{"op","open"},{"certificate",quick}}).at("ok") == true);
  CHECK(request({{"op","open"},{"certificate",main},{"screen",screens[0].at("id")}}).at("ok") == true);
  CHECK(host.viewers() == 2);
  CHECK(request(sync).at("screens") == screens && request(sync).at("sharing") == true);
  CHECK(request({{"op","open"},{"certificate",digest("bad")},{"screen",digest("gone")}}).at("screenMissing") == true);
  CHECK(host.viewers() == 2);
  if (screens.size() > 1) {
    CHECK(request({{"op","open"},{"certificate",digest("different")},{"screen",screens[1].at("id")}}).at("ok") == true);
    CHECK(request({{"op","close"},{"certificate",quick}}).at("ok") == true && host.viewers() == 2);
    CHECK(request(sync).at("screens") == screens);
  }
  host.disconnect();
  const auto group = digest("group");
  Json multi = {{"op","open"},{"certificate",group},{"screens",{screens[0].at("id"),screens[0].at("id")}},{"shown",several}};
  CHECK(request(multi).at("ok") == false && host.viewers() == 0);
  if (screens.size() > 1) {
    multi["screens"][1] = screens[1].at("id");
    {
      CHECK(request(multi).at("ok") == true && host.viewers() == 1);
      CHECK(request(sync).at("screens") == screens);
      CHECK(request({{"op","open"},{"certificate",quick},{"screen",screens[1].at("id")}}).at("ok") == true);
      CHECK(request({{"op","close"},{"certificate",group}}).at("ok") == true && host.viewers() == 1);
      CHECK(request({{"op","open"},{"certificate",main},{"screen",screens[0].at("id")}}).at("ok") == true);
      if (screens.size() > 2)
        CHECK(request({{"op","open"},{"certificate",digest("other")},{"screen",screens[2].at("id")}}).at("ok") == true);
      host.disconnect();
    }
  }
  owner.pause(true);
  CHECK(!owner.preview_epoch(guest.id()));
  CHECK(!request(sync).contains("screens"));
  owner.pause(false);
  auto missing = Json{{"op","open"},{"certificate",digest("missing")},{"screen",digest("gone")}};
  CHECK(request(missing).at("screenMissing") == true && !host.viewers());
  missing["screen"] = "DISPLAY1";
  CHECK(request(missing).at("ok") == false);
  // Screens that a feature makes.
  auto features = stand_in_features(temp.dir / "features");
  features.add("Multiple screens.dll");
  features.add("Other.exe");
  DesktopHost maker(owner, features, "", [] { return DesktopHost::Desktop::ready; });
  auto ask = [&](const Json &body) { return maker.handle(guest.identity(), body); };
  CHECK(ask(sync).at("screenMaker") == "Remote" && request(sync).at("screenMaker") == "");
  const auto cert = digest("virtual"), couple = digest("virtual pair");
  const Json open = {{"op","open"},{"certificate",cert},{"screens",{order()}}};
  const Json pair = {{"op","open"},{"certificate",couple},{"screens",{order(), order(1280, 720, 120)}},{"shown",several}};
  const Json beside = {{"op","open"},{"certificate",group},{"screens",{screens[0].at("id"), order()}},{"shown",several}};
  auto refused = [&](Json bad, auto change) {
    change(bad);
    try { CHECK(ask(bad).at("ok") == false); }
    catch (const Json::exception &) { /* Transport turns it into a refusal. */ }
    CHECK(!maker.viewers());
  };
  refused(open, [&](Json &r) { r["screen"] = screens[0].at("id"); });
  refused(open, [&](Json &r) { r["screens"] = Json::array(); });
  refused(open, [&](Json &r) { r["screens"][0].erase("feature"); });
  refused(open, [&](Json &r) { r["screens"][0]["feature"] = "Unknown"; });
  refused(open, [&](Json &r) { r["screens"][0]["feature"] = "Other"; });
  refused(open, [&](Json &r) { r["again"] = 1; });
  refused(pair, [&](Json &r) { while (r["screens"].size() <= capture_slots) r["screens"].push_back(order()); });
  refused(beside, [&](Json &r) { std::swap(r["screens"][0], r["screens"][1]); });
  refused(beside, [&](Json &r) { r["screens"][0] = digest("gone"); });
  refused(beside, [&](Json &r) { r.erase("shown"); });
  refused(beside, [&](Json &r) { r["shown"] = 1; });
  maker.set_rule(guest.id(),"ask","");
  CHECK(ask(open).at("challenge") == "ask" && !maker.viewers());
  CHECK(maker.wanted_feature(guest.id(), cert) == Json({{"feature","Remote"},{"beside",false}}) && maker.wanted_feature(owner.id(), cert).empty());
  refused({{"op","poll"},{"certificate",cert},{"screens",open.at("screens")}}, [](Json &) {});
  CHECK(owner.answer({guest.id(),cert,"open"},true));
  CHECK(ask({{"op","poll"},{"certificate",cert}}).at("ok") == true && maker.wanted_feature(guest.id(), cert).empty());
  maker.disconnect();
  CHECK(ask(beside).at("challenge") == "ask" && maker.wanted_feature(guest.id(), group).at("beside") == true);
  maker.disconnect();
  maker.set_rule(guest.id(),"instant","");
  maker.set_rule(guest.id(),"block","");
  CHECK(!maker.viewers() && ask(open).at("ok") == false);
  CHECK(!ask(sync).contains("screens"));
  std::puts("PASS a list of screens is checked as a whole, with approval, order and final revocation");
}

// A phone brings a code, a new PC knocks and waits for a yes.
static void welcome() {
  Welcome door;
  const Json file = {{"token","secret"}};
  const auto phone = digest("phone"), pc = digest("pc"), other = digest("other");
  const auto code = [](const std::string &given) -> Json { return {{"op","welcome"},{"code",given}}; };
  const auto knock = [](const std::string &name) -> Json { return {{"op","welcome"},{"name",name}}; };
  const auto in = [](const Json &reply) { return reply.at("ok") == true && reply.contains("invitation"); };
  CHECK(door.state().empty() && door.answer(phone, code("12345678")).at("ok") == false);
  auto right = door.open(file, true);
  CHECK(right.size() == 8 && door.state() == "open");
  rejected([&] { door.answer(pc, knock("KITCHEN")); });
  CHECK(!in(door.answer(phone, code("1"))) && in(door.answer(phone, code(right))) && door.state() == "used" && !in(door.answer(phone, code(right))));
  right = door.open(file, true);
  for (int i = 0; i < 5; ++i) CHECK(door.answer(phone, code("0")).at("wrong") == true);
  CHECK(door.state() == "blocked" && !in(door.answer(phone, code(right))));

  CHECK(door.open(file, false).empty() && door.knocking().empty());
  rejected([&] { door.answer(phone, code("")); });
  CHECK(door.answer(pc, knock("KITCHEN")).at("wait") == true && door.answer(other, knock("KITCHEN")).at("wait") == true);
  CHECK(door.knocking().size() == 2 && door.knocking()[0].at("name") == "KITCHEN");
  // The yes is for a key, not for a name.
  door.decide(pc, true);
  door.decide(digest("nobody"), true);
  CHECK(!in(door.answer(other, knock("KITCHEN"))) && in(door.answer(pc, knock("KITCHEN"))) && door.state() == "used" && !in(door.answer(other, knock("KITCHEN"))));
  door.open(file, false);
  CHECK(door.answer(pc, knock("a\nb")).at("ok") == false && door.answer(pc, knock("KITCHEN")).at("ok") == true);
  door.decide(pc, false);
  CHECK(door.knocking().empty() && door.answer(pc, knock("KITCHEN")).at("refused") == true);
  CHECK(door.answer(pc, knock("KITCHEN")).at("wait") == true && door.knocking().size() == 1);
  for (const auto name : {"1", "2", "3"}) CHECK(door.answer(digest(name), knock(name)).at("ok") == true);
  CHECK(door.answer(digest("4"), knock("4")).at("ok") == false && door.knocking().size() == 4);
  door.close();
  CHECK(door.state().empty() && door.knocking().empty() && door.answer(pc, knock("KITCHEN")).at("ok") == false);
  std::puts("PASS a phone needs the code, a new PC someone's yes, and both work once");
}

// A phone says itself what it is. That decides how it is listed, and never what it may do.
static void phones() {
  Temp temp;
  std::string id;
  {
    Device owner(temp.dir / "owner"), other(temp.dir / "other"), phone(temp.dir / "phone");
    const auto file = owner.prepare();
    owner.activate(file);
    for (auto guest : {&other, &phone}) {
      CHECK(!guest->activate(file));
      guest->complete_join(owner.id(), owner.handle(guest->identity(), guest->join_request(owner.id())));
    }
    other.reconcile(owner.id(), owner.handle(other.identity(), other.synchronize(owner.id())));
    id = phone.id();
    const auto hello = [&](const std::string &name) {
      auto request = phone.synchronize(owner.id());
      request["phone"] = name;
      return owner.handle(phone.identity(), request).at("ok") == true;
    };
    CHECK(!owner.is_phone(id) && hello("Galaxy") && owner.is_phone(id) && owner.members().at(id) == "Galaxy");
    CHECK(!hello("") && !hello("two\nlines") && !hello(std::string(129, 'x')));
    CHECK(hello("Renamed") && hello("Again") && owner.members().at(id) == "Renamed");
    owner.set_rule(id, "block", "");
    CHECK(owner.rule(id) == "block");
    // A PC says its name as well, for those who can't call it. Whoever knows it already keeps it, and where that PC is.
    const auto call = [&](const std::string &name) {
      auto request = other.synchronize(owner.id());
      request["name"] = name;
      return owner.handle(other.identity(), request).at("ok") == true && owner.members().at(other.id()) == name;
    };
    CHECK(!call("two\nlines") && call("NEWPC") && !call("Another") && owner.members().at(other.id()) == "NEWPC" && !owner.is_phone(other.id()));
    other.hear_of(owner.phones());
    CHECK(other.is_phone(id) && other.members().at(id) == "Renamed" && other.phones().empty());
    other.hear_of({{id, "New name"}});
    CHECK(other.members().at(id) == "New name" && other.phones().empty());
    owner.hear_of({{id, "Old name"}});
    CHECK(owner.members().at(id) == "Renamed");
    other.remember(owner.id(), "DESK");
    other.hear_of({{owner.id(), "Ghost"}, {digest("nobody"), "Ghost"}});
    CHECK(!other.is_phone(owner.id()) && other.members().at(owner.id()) == "DESK" && other.members().size() == 2);
    // Where a PC is outside of the house stays known until it says something else.
    CHECK(other.reach().empty());
    other.remember(owner.id(), "DESK", {"100.64.0.7", {"0A1B2C3D4E5F"}});
    rejected([&] { other.remember(owner.id(), "DESK", {std::string(16, '1'), {}}); });
    for (const char *card : {"", "0a1b2c3d4e5f", "0A1B2C3D4E5", "0A:1B:2C:3D:"}) rejected([&] { other.remember(owner.id(), "DESK", {"", {card}}); });
    CHECK(owner.reach().empty());
  }
  {
    Device other(temp.dir / "other");
    const auto owner = Device(temp.dir / "owner").id();
    CHECK(other.reach().size() == 1 && other.reach().at(owner) == Device::Reach({"100.64.0.7", {"0A1B2C3D4E5F"}}));
    other.remember(owner, "DESK");
    CHECK(other.reach().empty() && other.members().at(owner) == "DESK");
    // One that only writes messages stays out of the computers to watch, also while it is off.
    other.remember(owner, "DESK", Json{{"hosts",false}}.get<Device::Reach>());
    CHECK(Json::object().get<Device::Reach>().hosts);  // An older one always does.
  }
  Device owner(temp.dir / "owner"), other(temp.dir / "other");
  CHECK(!other.reach().at(owner.id()).hosts);
  CHECK(owner.is_phone(id) && owner.members().at(id) == "Renamed" && owner.rule(id) == "block" && !other.is_phone(id));
  std::puts("PASS a phone keeps its name and its rules, and nobody can turn a known PC into one");
}

static void recovery() {
  Temp temp;
  {
    Device owner(temp.dir / "founder"), manager(temp.dir / "manager");
    auto original = owner.prepare();
    owner.activate(original);
    auto join = [&](Device &guest) {
      CHECK(!guest.activate(original));
      guest.complete_join(owner.id(), owner.handle(guest.identity(), guest.join_request(owner.id())));
    };
    join(manager);
    Device removed(temp.dir / "removed");
    join(removed);
    manager.reconcile(owner.id(), owner.handle(manager.identity(), manager.synchronize(owner.id())));
    CHECK(manager.member(removed.id()));
    Device late(temp.dir / "late");
    join(late);
    replace_invitation(late, removed.id());
    replace_invitation(manager);
    auto denial = manager.handle(late.identity(), late.synchronize(manager.id()));
    CHECK(denial.at("ok") == false && denial.size() == 1);
    CHECK(!manager.member(late.id()) && !manager.member(removed.id()));
  }
  {
    Device manager(temp.dir / "manager"), late(temp.dir / "late"), removed(temp.dir / "removed");
    CHECK(manager.active() && !manager.member(late.id()) && !manager.member(removed.id()));
    std::puts("PASS discarded sender receives no copy, signed removal survives restart");
  }
  {
    Device sponsor(temp.dir / "sponsor"), other(temp.dir / "other");
    auto first = sponsor.prepare();
    sponsor.activate(first);
    const auto waiting = temp.dir / "waiting";
    std::string id;
    {
      Device guest(waiting);
      id = guest.id();
      guest.pause(true);
      CHECK(!guest.activate(first));
    }
    Device guest(waiting);
    auto lock = CreateFileW((temp.dir / "sponsor" / "profile.bin").c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    rejected([&] { sponsor.pause(true); });
    CHECK(sponsor.paused() && !sponsor.privacy_saved() && !sponsor.retry_privacy());
    rejected([&] { sponsor.pause(false); });
    CHECK(sponsor.paused() && !sponsor.privacy_saved());
    CloseHandle(lock);
    CHECK(sponsor.retry_privacy() && sponsor.privacy_saved() && sponsor.paused());
    sponsor.pause(false);
    auto replaced = replace_invitation(sponsor);
    rejected([&] { guest.activate(other.prepare()); });
    CHECK(!guest.activate(replaced));
    guest.complete_join(sponsor.id(), sponsor.handle(guest.identity(), guest.join_request(sponsor.id())));
    CHECK(guest.id() == id && guest.active() && guest.paused());
  }
  {
    Device sponsor(temp.dir / "sponsor");
    auto path = temp.dir / "waiting";
    std::string old;
    Json next;
    {
      Device guest(path);
      old = guest.id();
      guest.set_rule(sponsor.id(), "block", "");
      guest.allow(sponsor.id(), "Files", true);
      auto normal = sponsor.prepare();
      rejected([&] { guest.rejoin(normal); });
      next = replace_invitation(sponsor, old);
      guest.rejoin(next);
      CHECK(guest.id() != old && !guest.active());
      rejected([&] { guest.complete_join(sponsor.id(), Json{{"ok",false}}); });
      rejected([&] { guest.pause(false); });
    }
    {
      Device guest(path);
      CHECK(guest.id() == old && guest.paused());
      guest.rejoin(next);
      guest.complete_join(sponsor.id(), sponsor.handle(guest.identity(), guest.join_request(sponsor.id())));
      CHECK(!guest.active() && guest.awaiting_confirmation());
    }
    {
      Device guest(path);
      CHECK(guest.id() == old && guest.paused());
      rejected([&] { guest.confirm_rejoin(); });
      guest.rejoin(next);
      guest.complete_join(sponsor.id(), sponsor.handle(guest.identity(), guest.join_request(sponsor.id())));
      guest.confirm_rejoin();
      CHECK(guest.id() != old && guest.active() && guest.paused());
    }
    Device restored(path);
    CHECK(restored.paused() && restored.rule(sponsor.id()) == "block" &&
          restored.may_use(sponsor.id(), "Files"));
    CHECK(!sponsor.member(old) && sponsor.member(restored.id()));
    std::puts("PASS rejoin commits only after acceptance and preserves local restrictions");
  }
  {
    const auto path = temp.dir / "prior";
    std::string original;
    {
      Device prior(path);
      original = prior.id();
      prior.pause(true);
    }
    {
      Device again(path);
      CHECK(again.id() == original && again.paused() && again.rule("") == "instant");
      rejected([&] { again.set_rule("", "password", ""); });
      rejected([&] { again.set_rule("", "unknown", ""); });
      rejected([&] { again.set_rule("", "default", ""); });
      again.set_rule("", "password", "a sample");
    }
    {
      Profile store(path);
      Json data = store.load().value();
      CHECK(data.dump().find("a sample") == std::string::npos);
      data["rules"][""][1] = "invalid";
      store.save(data);
    }
    rejected([&] { Device invalid(path); });
    std::puts("PASS a password never goes to disk, and an invalid verifier is rejected");
  }
  storage_failure(false);
  storage_failure(true);
}

static void storage_failure(bool pause) {
  Temp temp;
  {
    auto path = temp.dir / "storage";
    Device owner(path), manager(temp.dir / "editor"), guest(temp.dir / "outgoing");
    auto invite = owner.prepare();
    owner.activate(invite);
    for (auto pc : {&guest, &manager}) {
      pc->activate(invite);
      pc->complete_join(owner.id(), owner.handle(pc->identity(), pc->join_request(owner.id())));
    }
    manager.reconcile(owner.id(), owner.handle(manager.identity(), manager.synchronize(owner.id())));
    const auto before = owner.stream_epoch(manager.id());
    CHECK(before && owner.allowed(guest.id()));
    owner.allow(manager.id(), "Files", true);
    owner.allow(manager.id(), "AI agents", true);
    replace_invitation(manager, guest.id());
    auto update = manager.synchronize(owner.id());
    auto lock = CreateFileW((path / "profile.bin").c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    CHECK(owner.handle(manager.identity(), update).at("ok") == false);
    CHECK(owner.storage_blocked() && !owner.allowed(guest.id()) && !owner.stream_epoch(manager.id()));
    rejected([&] { owner.retry_sync(); });
    if (pause) rejected([&] { owner.pause(true); });
    CloseHandle(lock);
    if (pause) CHECK(owner.retry_privacy() && owner.paused());
    else owner.retry_sync();
    CHECK(!owner.storage_blocked() && owner.active() && !owner.member(guest.id()) && !owner.stream_epoch(manager.id()));
    CHECK(owner.handle(manager.identity(), update).at("ok") == true);
    CHECK(owner.stream_epoch(manager.id()) && owner.stream_epoch(manager.id()) != before);
    std::puts("PASS failed revocation write stops access until durable retry and fresh sync");
    const auto previous = owner.stream_epoch(manager.id());
    owner.network_changed();
    CHECK(!owner.stream_epoch(manager.id()) && owner.member(manager.id()));
    CHECK(owner.handle(manager.identity(), update).at("ok") == true);
    CHECK(owner.stream_epoch(manager.id()) && owner.stream_epoch(manager.id()) != previous);
    std::puts("PASS changing networks requires a fresh sync");
  }
  {
    Device owner(temp.dir / "storage"), manager(temp.dir / "editor"), guest(temp.dir / "outgoing");
    CHECK(!owner.member(guest.id()) &&
          owner.may_use(manager.id(), "Files") && owner.may_use(manager.id(), "AI agents"));
    CHECK(owner.paused() == pause && owner.privacy_saved() && owner.allowed(manager.id()) == !pause);
    std::puts("PASS pending removal and unrelated rights survive restart");
  }
}

// This test program is also the feature it tests: it sends back what it gets, and "stay" starts a program that outlives a channel.
static int guest() {
  static std::atomic_bool deaf = false;
  for (std::string line; std::getline(std::cin, line);) {
    while (deaf) Sleep(1000);
    const auto order = Json::parse(line);
    if (order.contains("noted")) continue;
    const auto name = order.at("channel").get<std::string>();
    std::thread([name] {
      const auto channel = LocalPipe::connect({name.begin(), name.end()});
      for (std::string bytes; channel && channel->read(bytes); bytes.clear()) {
        if (bytes.starts_with("stay")) {
          STARTUPINFOW start{sizeof(start)};
          PROCESS_INFORMATION child{};
          wchar_t command[] = L"ping.exe -n 60 127.0.0.1";
          CHECK(CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &child));
          std::cout << Json{{"did","started a program"}}.dump() << '\n' << Json{{"tasks",Json::array({"ping"})}}.dump() << std::endl;
          bytes = std::to_string(child.dwProcessId);
        }
        // What a program with bad intentions could try.
        if (bytes.starts_with("deep")) std::cout << "{\"tasks\":" << std::string(30000, '[') << std::string(30000, ']') << "}" << std::endl;
        if (bytes.starts_with("endless")) for (;;) std::cout << Json{{"tasks",Json::array({"more"})}}.dump() << std::endl;
        if (bytes.starts_with("deaf")) deaf = true;
        if (bytes.starts_with("chatty")) for (;;) std::cout << Json{{"did",std::string(8000, 'x')}}.dump() << std::endl;
        if (bytes.starts_with("leave")) return channel->write("bye"), void();
        if (!channel->write(bytes)) return;
      }
    }).detach();
  }
  return 0;
}

static void channels() {
  Temp temp;
  {
    Device remote(temp.dir / "remote");
    const auto path = temp.dir / "inbox";
    {
      Device inbox(path);
      auto invite = inbox.prepare();
      CHECK(inbox.activate(invite) && !remote.activate(invite));
      remote.complete_join(inbox.id(), inbox.handle(remote.identity(), remote.join_request(inbox.id())));
      inbox.set_receive("Mail", "", 1);
      inbox.set_receive("Mail", remote.id(), 2);
    }
    Device restored(path);
    CHECK(restored.receive_mask("Mail", remote.id()) == 0);
    restored.set_receive("Mail", "", 3);
    CHECK(restored.receive_mask("Mail", remote.id()) == 2);
    restored.allow(remote.id(), "Mail", false);
    CHECK(restored.receive_mask("Mail", remote.id()) == 0);
    restored.allow(remote.id(), "Mail", true);
    CHECK(restored.receive_mask("Mail", remote.id()) == 2);
    std::puts("PASS inbox limits survive restart and permission changes");
  }
  Device host(temp.dir / "host"), viewer(temp.dir / "viewer"), stranger(temp.dir / "stranger");
  const auto file = host.prepare();
  CHECK(host.activate(file) && !viewer.activate(file));
  viewer.complete_join(host.id(), host.handle(viewer.identity(), viewer.join_request(host.id())));
  wchar_t self[MAX_PATH];
  CHECK(GetModuleFileNameW(nullptr, self, MAX_PATH));
  Features features;
  features.add(self);
  const auto feature = std::filesystem::path(self).stem().string();
  auto door = std::make_unique<Channels>(host, features, temp.dir);
  const std::string local = "127.0.0.1";
  Transport server(host.identity(), local, 0, 0, [&](EVP_PKEY *key, const Json &request) -> Reply {
    if (request.at("op") == "channel") return door->open(device_id(key), {{"op","channel"},{"feature",request.at("feature")}});
    return request;
  });
  Transport client(viewer.identity(), local, 0, 0, {}), foreign(stranger.identity(), local, 0, 0, {});
  const Endpoint endpoint{"127.0.0.1", server.port(), host.id()};
  const auto me = user_id(own_token().get());
  struct Call {
    std::unique_ptr<LocalPipe> pipe;
    std::jthread carrier;
    Json answer;
  };
  auto call = [&](Transport &from, const std::string &wanted) {
    const auto name = L"Test." + std::to_wstring(GetTickCount64()) + std::to_wstring(rand());
    auto end = LocalPipe::create(name, me);
    Call result;
    result.pipe = LocalPipe::connect(name);
    CHECK(end && result.pipe && end->accept(1000));
    result.carrier = std::jthread([&from, &endpoint, wanted, pipe=end->take()](std::stop_token stop) mutable {
      from.pass_on(endpoint, endpoint.id, {{"op","channel"},{"feature",wanted}}, std::move(pipe), stop);
    });
    std::string line;
    while (line.find('\n') == line.npos) CHECK(result.pipe->read(line, 8000));
    result.answer = Json::parse(line);
    return result;
  };
  auto reason = [&](Transport &from, const std::string &wanted) { return call(from, wanted).answer.value("reason", "none"); };
  auto says = [&](Call &on, const std::string &word) {
    std::string answer;
    CHECK(on.pipe->write(word) && on.pipe->read(answer, 8000));
    return answer;
  };
  CHECK(reason(client, "Something else") == "missing" && reason(client, feature) == "permission" && reason(foreign, feature) == "none");
  rejected([&] { door->allow(stranger.id(), feature, true); });
  rejected([&] { door->allow(viewer.id(), "Something else", true); });
  door->allow(viewer.id(), feature, true);
  CHECK(reason(foreign, feature) == "none" && door->status().at("working").empty());
  std::puts("PASS only an allowed PC of the Hive gets in, and nothing starts before that");
  {
    auto first = call(client, feature), second = call(client, feature);
    CHECK(first.answer.at("ok") == true && second.answer.at("ok") == true);
    CHECK(says(first, "one") == "one" && says(second, "two") == "two" && door->status().at("working").size() == 1);
    // Short requests get through while channels are open and busy.
    std::string received;
    const std::string much(20'000'000, 'x');
    std::jthread reader([&] { while (received.size() < much.size() && first.pipe->read(received, 20000)); });
    std::jthread writer([&] { CHECK(first.pipe->write(much)); });
    for (int i = 0; i < 20; ++i) CHECK(client.request(endpoint, host.id(), {{"op","hello"}}).at("op") == "hello");
    writer.join();
    reader.join();
    CHECK(received == much);
    CHECK(says(second, "leave") == "bye");
    std::string rest;
    CHECK(!second.pipe->read(rest, 8000) && says(first, "still") == "still");
  }
  std::puts("PASS several channels at once, 20 MB in both directions, last words arrive");
  auto running = [](const std::string &id) {
    const chubby::LocalHandle process(OpenProcess(SYNCHRONIZE, FALSE, DWORD(std::stoul(id))));
    return process && WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT;
  };
  // Windows ends everything at once, but each program is gone only a few milliseconds later.
  auto ended = [&](const std::string &id) { return soon([&] { return !running(id); }, 1); };
  auto closed = [](Call &on) {
    const auto begin = GetTickCount64();
    for (std::string rest; on.pipe->read(rest, 8000);) {}
    return GetTickCount64() - begin < 7000;
  };
  std::string program;
  {
    auto starting = call(client, feature);
    program = says(starting, "stay");
  }
  Sleep(300);
  CHECK(running(program) && door->status().at("working").at(0).at("tasks") == Json::array({"ping"}));
  auto open = call(client, feature);
  door->allow(viewer.id(), feature, false);
  CHECK(closed(open) && ended(program) && door->status().at("working").empty() && reason(client, feature) == "permission");
  std::puts("PASS a program outlives its channel, and losing the permission ends it with everything it started");
  door->allow(viewer.id(), feature, true);
  open = call(client, feature);
  program = says(open, "stay");
  host.pause(true);
  door->check();
  CHECK(running(program) && says(open, "paused") == "paused");
  const auto start = GetTickCount64();
  door->stop(feature, true);
  CHECK(closed(open) && ended(program) && GetTickCount64() - start < 1000 && reason(client, feature) == "stopped");
  CHECK(door->status().at("entries").size() == 2 && door->status().at("entries").at(1).at("text") == "started a program");
  door = std::make_unique<Channels>(host, features, temp.dir);
  CHECK(door->status().at("entries").size() == 2 && reason(client, feature) == "stopped");
  door->stop(feature, false);
  open = call(client, feature);
  CHECK(open.answer.at("ok") == true && says(open, "again") == "again");
  std::puts("PASS stop ends it at once and lasts, pausing streams doesn't, and what happened stays written down");
  // A guest has the user's rights, so what runs there may have changed it. It must not hold up or end the service.
  const auto quickly = [&](auto action) {
    const auto begin = GetTickCount64();
    action();
    CHECK(GetTickCount64() - begin < 1500);
  };
  CHECK(open.pipe->write("deep") && closed(open));
  quickly([&] { while (!door->status().at("working").empty()) Sleep(10); });
  open = call(client, feature);
  CHECK(open.pipe->write("endless"));
  Sleep(300);
  quickly([&] { door->stop(feature, true); });
  CHECK(closed(open));
  door->stop(feature, false);
  open = call(client, feature);
  CHECK(says(open, "deaf") == "deaf");
  quickly([&] { rejected([&] { for (int i = 0; i < 5000; ++i) door->open(viewer.id(), {{"op","channel"},{"feature",feature}}); }); });
  quickly([&] { door->check(); });
  CHECK(closed(open) && call(client, feature).answer.at("ok") == true);
  std::puts("PASS a guest that is deaf, endless or talks nonsense ends, and nobody waits for it");
  open = call(client, feature);
  {
    // Nothing can be written now, as with a full disk.
    const chubby::LocalHandle held(CreateFileW((temp.dir / "activity.log").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    const auto before = door->status().at("entries").size();
    CHECK(open.pipe->write("stay") && closed(open) && door->status().at("entries").size() == before);
  }
  open = call(client, feature);
  CHECK(open.pipe->write("chatty") && closed(open));
  const auto size = std::filesystem::file_size(temp.dir / "activity.log");
  CHECK(size > 1'900'000 && size < 2'100'000);
  std::puts("PASS a guest ends if the diary can't take what it wants to do, or if it tries to flood it");
  host.belongs_to("S-1-5-21-1");
  CHECK(!host.may_use(viewer.id(), feature));
  door->allow(viewer.id(), feature, true);
  host.belongs_to("S-1-5-21-1");
  CHECK(host.may_use(viewer.id(), feature));
  std::puts("PASS another Windows user starts without the permissions of the one before");
  {
    // A feature that accompanies streams needs a stream and no permission, but the user here can take it away.
    host.pause(false);
    Features streaming;
    streaming.add(self, {"COMPANION"});
    Channels companions(host, streaming, temp.dir / "viewer");
    const Json order = {{"op","channel"},{"feature",feature}};
    const auto answer = [&](bool watches = false) { return companions.open(viewer.id(), order, watches).message.value("reason", "none"); };
    CHECK(answer() == "permission");
    companions.allow(viewer.id(), feature, true);
    CHECK(answer() == "permission");
    CHECK(answer(true) == "none" && answer() == "none" && companions.status().at("working").size() == 1);
    companions.allow(viewer.id(), feature, false);
    CHECK(answer() == "permission" && companions.status().at("working").empty());
    companions.allow(viewer.id(), feature, true);
    CHECK(answer() == "none");
    host.pause(true);
    companions.check();
    CHECK(answer() == "permission" && companions.status().at("working").empty());
    host.pause(false);
    CHECK(answer() == "none");
    companions.stop(feature, true);
    CHECK(answer() == "stopped" && companions.status().at("working").empty());
    companions.stop(feature, false);
    std::puts("PASS a feature that belongs to streams only works for a PC that watches, unless it is switched off");
    {
      Features filtered;
      filtered.add(self, {"EVERYONE", "RECEIVE"});
      Channels inbox(host, filtered, temp.dir / "viewer");
      inbox.set_receive(feature, "", 3);
      inbox.set_receive(feature, viewer.id(), 3);
      auto connected = inbox.open(viewer.id(), order);
      CHECK(connected.message.at("ok") == true && inbox.status().at("working").size() == 1);
      inbox.set_receive(feature, "", 1);
      CHECK(inbox.status().at("working").empty() && host.receive_mask(feature, viewer.id()) == 1);
      inbox.set_receive(feature, viewer.id(), 2);
      CHECK(host.receive_mask(feature, viewer.id()) == 0 && inbox.open(viewer.id(), order).message.at("ok") == false);
      inbox.set_receive(feature, "", 3);
      CHECK(host.receive_mask(feature, viewer.id()) == 2);
      CHECK(inbox.open(viewer.id(), order).message.at("ok") == true);
      inbox.set_receive(feature, viewer.id(), 0);
      CHECK(inbox.status().at("working").empty() && inbox.open(viewer.id(), order).message.at("ok") == false);
      inbox.set_receive(feature, viewer.id(), 3);
      inbox.set_receive(feature, "", 0);
      CHECK(host.stopped(feature) && inbox.open(viewer.id(), order).message.at("ok") == false);
      rejected([&] { inbox.set_receive(feature, "", 4); });
      inbox.set_receive(feature, "", 3);
      std::puts("PASS inbox limits intersect, close active guests and block new connections");
    }
    // On the PC that watches, its program runs along. Switching one PC off begins anew without it, so nothing of it is left.
    auto log = temp.dir / "companion.txt";
    SetEnvironmentVariableA("CHUBBY_COMPANION", log.string().c_str());
    const auto heard = [&](const std::string &end) {
      for (int i = 0; i < 100; ++i, Sleep(20)) {
        std::ifstream in(log);
        const std::string all(std::istreambuf_iterator<char>(in), {});
        if (all.ends_with(end + "\n")) return true;
      }
      return false;
    };
    auto both = Json::array();
    both.push_back({{"peer",viewer.id()},{"windows",{1}}});
    const auto told = [&](const Json &list) { return Json{{"self",host.id()},{"watching",list}}.dump(); };
    companions.watching(Json::array());
    CHECK(!std::filesystem::exists(log));
    companions.watching(both);
    CHECK(heard("started\n" + told(both)));
    companions.watching(Json::array());
    CHECK(heard(told(both) + "\n" + told(Json::array())));
    companions.watching(both);
    companions.allow(viewer.id(), feature, false);
    Sleep(200);
    CHECK(heard(told(both)));
    companions.allow(viewer.id(), feature, true);
    CHECK(heard("started\n" + told(both)));
    std::puts("PASS its program runs along with streams, and never for a PC that is switched off");
    // A feature that shows the user here who watches. It hears about every change once, and ends with the last one who watches.
    Features showing;
    showing.add(self, {"WATCHED"});
    Channels shows(host, showing, temp.dir);
    const auto audience = [](const Json &who, int control) { return Json{{"watching",who},{"control",control},{"moving",false},{"screens",{"\\\\.\\DISPLAY1"}}}; };
    auto one = Json::array(), two = Json::array();
    one.push_back({{"name","first"},{"number",0}});
    two = one;
    two.push_back({{"name","second"},{"number",3}});
    log = temp.dir / "display.txt";
    SetEnvironmentVariableA("CHUBBY_COMPANION", log.string().c_str());
    shows.audience(audience(Json::array(), 0));
    CHECK(!std::filesystem::exists(log));
    for (int i = 0; i < 3; ++i) shows.audience(audience(one, 0));
    CHECK(heard("started\n" + audience(one, 0).dump()));
    shows.audience(audience(two, 1));
    CHECK(heard(audience(one, 0).dump() + "\n" + audience(two, 1).dump()));
    shows.stop(feature, true);
    shows.audience(audience(two, 1));
    shows.stop(feature, false);
    shows.audience(audience(two, 1));
    CHECK(heard("started\n" + audience(two, 1).dump()));
    shows.audience(audience(Json::array(), 1));
    shows.audience(audience(one, 0));
    CHECK(heard("started\n" + audience(one, 0).dump()));
    std::puts("PASS a display hears who watches and who is at the controls, and ends when nobody does");
  }
  open = call(client, feature);
  door.reset();
  CHECK(closed(open));
}

static void control_pipe() {
  Temp temp;
  std::unique_ptr<LocalPipe> server;
  const chubby::LocalHandle closing(CreateEventW(nullptr, TRUE, FALSE, nullptr));
  const auto name = temp.dir.filename().wstring();
  HANDLE own = nullptr;
  CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &own));
  const auto me = user_id(chubby::LocalHandle(own).get());
  server = LocalPipe::create(name, me, closing.get());
  CHECK(server && !LocalPipe::create(name, me));
  CHECK(!server->accept(50));
  std::unique_ptr<LocalPipe> client;
  // One launcher leaves, and the next one finds the same pipe.
  for (int round = 0; round < 2; ++round) {
    std::string word;
    {
      std::jthread waiting([&] { CHECK(server->accept(2000)); });
      for (int i = 0; i < 100 && !client; ++i, Sleep(20)) client = LocalPipe::connect(name);
    }
    CHECK(client && !LocalPipe::connect(name) && GetLastError() == ERROR_PIPE_BUSY);
    CHECK(client->write("hello") && server->read(word) && word == "hello" && server->write("bye"));
    if (round) break;
    std::jthread leaving([&] { std::string last; while (client->read(last)); CHECK(last == "bye"); client.reset(); });
    server->release();
  }
  std::string last;
  CHECK(client->read(last) && last == "bye");
  // A normal program can claim the name, but never pass for the service.
  CHECK(!client->trusted());
  // A waiting read must not hold up a write in the other direction, or from another thread.
  std::string at_server, at_client;
  std::jthread reader([&] { while (at_server.size() < 300000 && server->read(at_server)); });
  std::jthread answers([&] { while (at_client.size() < 2000 && client->read(at_client)); });
  Sleep(100);
  {
    std::jthread one([&] { for (int i = 0; i < 1000; ++i) CHECK(server->write("A")); });
    std::jthread two([&] { for (int i = 0; i < 1000; ++i) CHECK(server->write("B")); });
    CHECK(client->write(std::string(300000, 'x')));
  }
  reader.join();
  answers.join();
  CHECK(at_server == std::string(300000, 'x') && at_client.size() == 2000);
  // Windows can stop the service while the launcher is connected but silent.
  std::string rest;
  std::jthread stop([&] { Sleep(100); SetEvent(closing.get()); });
  CHECK(!server->read(rest));
  stop.join();
  server.reset();
  CHECK(!client->read(rest) && !client->write("late"));
  // Nobody connects before Windows stops the service. A pipe for somebody else stays closed.
  server = LocalPipe::create(name, L"S-1-5-32-546", closing.get());
  CHECK(server && !LocalPipe::connect(name) && GetLastError() == ERROR_ACCESS_DENIED && !server->accept(INFINITE));
  server.reset();
  CHECK(!LocalPipe::connect(name));
  // Without an installed service the program works on its own.
  relay(temp.dir / "current" / "ChubbyService.exe", temp.dir / "device");
  CHECK(!user_token());
  std::puts("PASS local control pipe carries both directions at once, is told apart from an impostor and closes cleanly");
}

static void moving_in() {
  Temp temp;
  const auto user = temp.dir / "user" / "device", pc = temp.dir / "pc";
  std::string id;
  {
    Device before(user);
    before.prepare();
    before.pause(true);
    id = before.id();
  }
  std::filesystem::create_directory(user / "privacy.pending");
  take_over(user, pc);
  CHECK(!fs::exists(user));
  {
    Device now(pc);
    CHECK(now.id() == id && now.paused() && !now.privacy_saved() && !now.draft().empty());
  }
  // Nothing in the old folder, so nothing is made up.
  take_over(user, temp.dir / "other");
  CHECK(!fs::exists(temp.dir / "other"));
  take_over(user, pc);  // Nothing left to do.
  CHECK(Device(pc).id() == id);
  std::puts("PASS the PC takes over the identity of the user who set it up, with everything that belongs to it");
}

static void host_options() {
  Temp temp;
  const Json standard = {{"encoder","auto"},{"priority","latency"},{"formats","all"},{"hdr","auto"},{"sound","on"},{"render","off"},{"renderWait","5"},{"renderCalm","10"},{"renderUse","30"},{"renderShare","5"},{"renderLate","15"}};
  CHECK(host_config(standard).empty());
  CHECK(host_config(read_host_options({{"hdr","off"}})) == "av1_mode = 2\nhevc_mode = 2\n");
  CHECK(host_config(read_host_options({{"hdr","off"},{"formats","hevc"}})) == "av1_mode = 1\nhevc_mode = 2\n");
  rejected([] { read_host_options({{"hdr","force"}}); });
  {
    Device pc(temp.dir);
    CHECK(pc.host_options() == standard);
    auto options = standard;
    options["encoder"] = "nvenc";
    options["formats"] = "h264";
    options["hdr"] = "off";
    options["sound"] = "off";
    options["render"] = "on";
    options["renderWait"] = "037";
    options["renderLate"] = "25";
    CHECK(pc.set_host_options(options));
    options["renderWait"] = "37";
    CHECK(!pc.set_host_options(options));
    for (const Json &bad : {Json{{"encoder","nvenc\nport = 1"}}, Json{{"encoder",1}}, Json{{"global_prep_cmd","x"}}, Json{{"renderWait","0"}}, Json{{"renderCalm","601"}}, Json{{"renderUse","5\nport = 1"}}, Json{{"renderLate",""}},
                             Json{{"renderShare",5}}, Json{{"renderShare","-5"}}, Json::array()})
      rejected([&] { pc.set_host_options(bad); });
  }
  {
    Device pc(temp.dir);
    CHECK(pc.host_options().at("hdr") == "off");
    CHECK(host_config(pc.host_options()) == "encoder = nvenc\nav1_mode = 1\nhevc_mode = 1\nstream_audio = disabled\nrender = 1\nrender_wait = 37\nrender_calm = 10\nrender_use = 30\nrender_share = 5\nrender_late = 25\n");
  }
  {
    Profile store(temp.dir);
    auto state = store.load().value();
    CHECK(!state.at("hostOptions").contains("hdr") && state.at("offerHdr") == "off");
    state["hostOptions"]["encoder"] = "from-the-future";
    store.save(state);
  }
  Device newer(temp.dir);
  CHECK(newer.host_options() == standard);
  std::puts("PASS host picture and sound choices persist, stay on the fixed list and survive an unknown value");
}

static void hosting_timer() {
  Temp temp;
  const auto &path = temp.dir;
  for (const std::string mode : {"hide", "blur", "normal"}) {
    Device(path).set_preview_mode(mode);
    const auto saved = Profile(path).load().value();
    CHECK(saved.at("paused") == (mode != "normal") && saved.at("privacy") == (mode != "normal"));
    Device restarted(path);
    CHECK(!restarted.paused() && restarted.preview_mode() == mode);
  }
  HANDLE lock;
  {
    Device pc(path);
    lock = CreateFileW((path / "profile.bin").c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    rejected([&] { pc.pause_hosting(1); });
    CHECK(pc.paused() && !pc.privacy_saved() && !pc.hosting_minutes());
  }
  {
    Device pc(path);
    CHECK(pc.paused() && !pc.privacy_saved() && !pc.retry_privacy());
    CloseHandle(lock);
    CHECK(pc.retry_privacy() && pc.privacy_saved());
  }
  {
    Device pc(path);
    CHECK(pc.paused() && pc.privacy_saved() && !std::filesystem::exists(path / "privacy.pending"));
    pc.pause(false);
    std::puts("PASS failed pause stays private on restart and recovers without the marker");
    rejected([&] { pc.pause_hosting(5); });
    rejected([&] { pc.pause_hosting(-2); });
    CHECK(!pc.hosting_minutes());
    pc.pause_hosting(4);
    pc.network_changed();
    CHECK(pc.hosting_minutes() == 240 && !pc.paused());
  }
  {
    Device pc(path);
    CHECK(pc.hosting_minutes() == 240 && !pc.paused());
    pc.pause(true);
    pc.pause_hosting(0);
    CHECK(pc.paused() && !pc.hosting_minutes());
    pc.pause_hosting(1);
  }
  {
    Profile store(path);
    auto state = store.load().value();
    state["resumeAt"] = 1;
    store.save(state);
  }
  {
    Device pc(path);
    CHECK(pc.paused() && !pc.hosting_minutes());
    pc.pause_hosting(-1);
  }
  {
    Device pc(path);
    pc.pause(false);
    CHECK(!pc.paused() && pc.hosting_minutes() == -1);
  }
  {
    Profile store(path);
    auto state = store.load().value();
    CHECK(state.at("pausedBoot").get<uint64_t>() > 1);
    state["pausedBoot"] = 1;
    store.save(state);
  }
  Device restarted(path);
  CHECK(!restarted.paused() && !restarted.hosting_minutes());
  std::puts("PASS hosting timer and Windows restart marker independent of indefinite pause");
}

// What the Hive wants installed, and when a PC has nothing left to do for it.
static void updates() {
  Temp temp;
  const Version old{std::string(64, 'A'), 1023, 100}, next{std::string(64, 'B'), 1023, 200}, other{std::string(64, 'C'), 1023, 300};
  std::optional<Device> owner(std::in_place, temp.dir / "owner"), guest(std::in_place, temp.dir / "guest");
  const auto file = owner->prepare();
  CHECK(owner->activate(file) && !guest->activate(file));
  guest->complete_join(owner->id(), owner->handle(guest->identity(), guest->join_request(owner->id())));
  const auto sync = [&] { guest->reconcile(owner->id(), owner->handle(guest->identity(), guest->synchronize(owner->id()))); };
  const auto wish = [](Device &pc, const Version &version) {
    CHECK(pc.manage({{"op","update"},{"revision",pc.hive_info().at("revision")},{"password",""},{"version",version.json()}}).at("ok") == true);
  };
  sync();
  // A build that nobody packed can't be compared, so it never follows.
  wish(*owner, next);
  CHECK(!owner->due() && owner->hive_info().at("update").at("due") == false);
  owner->runs(old);
  sync();
  guest->runs(old);
  CHECK(!owner->due() && !guest->due());  // What was wanted before a PC ran this version doesn't concern it.
  // The usual case: one PC got the new version by hand, and the other one shall follow.
  owner->runs(next);
  wish(*owner, next);
  CHECK(!owner->due() && !guest->due());
  sync();
  CHECK(!owner->due() && guest->due() == next && guest->hive_info().at("update").at("due") == true);
  guest.reset();
  guest.emplace(temp.dir / "guest");  // It also remembers that after a restart.
  guest->runs(old);
  CHECK(guest->due() == next);
  // It didn't work. Nobody tries that again and again, but anyone can ask again.
  guest->settle(next);
  CHECK(!guest->due());
  guest.reset();
  guest.emplace(temp.dir / "guest");
  guest->runs(old);
  CHECK(!guest->due());
  sync();
  wish(*owner, next);
  sync();
  CHECK(guest->due() == next);
  guest->settle(next);
  guest->runs(next);
  CHECK(!guest->due() && !owner->due());
  // Going back concerns everyone, also the PC where it was asked for.
  sync();
  wish(*guest, old);
  sync();
  CHECK(guest->due() == old && owner->due() == old);
  // Someone who installs a version by hand keeps it.
  owner->runs(other);
  CHECK(!owner->due() && guest->due() == old);
  // The wish changes while a version is about to be installed. The new one stays open.
  rejected([&] { guest->settle(next); });
  guest->settle(old);
  wish(*guest, other);
  guest->runs(old);
  CHECK(guest->due() == other);
  // The installer failed before it stopped the service. Whoever asks again must not be told that this version is already here.
  guest->settle(other);
  CHECK(!guest->due());
  guest->runs(old);
  CHECK(!guest->due());
  wish(*guest, other);
  CHECK(guest->due() == other);
  // A copy of the private file only proves the membership.
  const auto copy = owner->manage({{"op","copy"},{"revision",owner->hive_info().at("revision")},{"password",""}});
  CHECK(!copy.contains("mask") && Invitation::read(parse_record(copy.at("invitation").get<std::string>()), release).features == 0);
  std::puts("PASS a PC follows a version once, also after a restart, gives up after a failure and leaves alone what someone installed by hand");

  // Each PC keeps its own features, whatever the one that asks has.
  sync();
  const Version messages{std::string(64, 'D'), 64, 400}, everything{std::string(64, 'E'), 1023, 500}, legacy{std::string(64, 'F'), 255, 50};
  guest->runs(messages);
  wish(*owner, everything);
  sync();
  CHECK(guest->due() == Version(everything.list, 64, 500) && guest->hive_info().at("update").at("features") == 64);
  rejected([&] { guest->settle(everything); });
  guest->settle(*guest->due());
  guest->runs({everything.list, 64, 500});
  CHECK(!guest->due());
  // The same list with other features is no other version.
  wish(*owner, everything);
  sync();
  CHECK(!guest->due() && !guest->hive_info().at("update").at("due"));
  // Hosting and watching came with every older version. Only a PC that has all of it can go back to one.
  owner->runs(everything);
  wish(*guest, legacy);
  sync();
  CHECK(!guest->due() && guest->hive_info().at("update").at("unfit") == true && owner->due() == legacy);
  owner->runs({everything.list, 1023 - 1, 500});
  wish(*guest, legacy);
  sync();
  CHECK(!owner->due());
  std::puts("PASS a wish never changes the features of a PC, and going back needs all of them");
}

// Who decides about a new PC, and that nobody is asked twice.
static void letting_in() {
  Temp temp;
  Device owner(temp.dir / "owner");
  const auto configure = [](Device &pc, const char *management, const std::string &join, const std::string &password, const std::string &current = {}) {
    pc.manage({{"op","configure"},{"management",management},{"managementPassword",password},{"join",join},{"joinPassword",""},{"password",current},
               {"admins",std::string_view(management) == "restricted" ? Json::array({pc.id()}) : Json::array()},{"revision",pc.hive_info().at("revision")}});
  };
  const auto why = [](auto act) { try { act(); } catch (const Device::Refused &error) { return std::string(error.what()); } return std::string(); };
  owner.activate(owner.prepare({{"management","restricted"},{"managementPassword",""},{"join","ask"},{"joinPassword",""}}));
  CHECK(owner.rule("") == "ask");
  auto file = [&](const std::string &password = {}) {
    return parse_record(owner.manage({{"op","copy"},{"revision",owner.hive_info().at("revision")},{"password",password}}).at("invitation").get<std::string>());
  };
  // As service/main.cpp asks: first whether to begin, then with a name.
  struct Applicant {
    Device pc;
    std::string nonce = random_secret();
    Applicant(const fs::path &folder, const Json &invitation) : pc(folder) { pc.activate(invitation); }
    Json ask(Device &sponsor) {
      auto request = pc.join_request(sponsor.id());
      if (sponsor.handle(pc.identity(), request).contains("begin")) {
        request["nonce"] = nonce;
        request["name"] = "KITCHEN";
      }
      return sponsor.handle(pc.identity(), request);
    }
    bool in(Device &sponsor) {
      const auto reply = ask(sponsor);
      if (reply.contains("copy")) pc.complete_join(sponsor.id(), reply);
      return reply.contains("copy");
    }
  };
  Applicant kitchen(temp.dir / "kitchen", file()), stranger(temp.dir / "stranger", file());
  CHECK(kitchen.ask(owner).at("challenge") == "ask" && owner.join_prompts().size() == 1);
  owner.let_in(kitchen.pc.id());
  CHECK(stranger.ask(owner).at("challenge") == "ask" && kitchen.in(owner) && kitchen.pc.rule("") == "ask");
  CHECK(stranger.ask(owner).at("challenge") == "ask");
  std::puts("PASS a yes counts for exactly one device, once, and the new PC asks before anyone streams from it");

  // The rules changed after the yes.
  owner.let_in(stranger.pc.id());
  configure(owner, "restricted", "block", "");
  CHECK(stranger.ask(owner) == Json({{"ok",false}}));
  configure(owner, "restricted", "ask", "");
  CHECK(stranger.ask(owner).at("challenge") == "ask");
  std::puts("PASS a yes ends with the rules it was given under");

  // A member that may not manage the Hive can't decide who joins it, and says where to go instead.
  const auto sync = [&] { kitchen.pc.reconcile(owner.id(), owner.handle(kitchen.pc.identity(), kitchen.pc.synchronize(owner.id()))); };
  sync();
  Applicant late(temp.dir / "late", file());
  rejected([&] { kitchen.pc.let_in(late.pc.id()); });
  CHECK(why([&] { kitchen.pc.manage({{"op","copy"},{"revision",kitchen.pc.hive_info().at("revision")},{"password",""}}); }) == "rights");
  std::puts("PASS only an administrator lets someone in");

  configure(owner, "protected", "ask", "honey");
  CHECK(why([&] { file("salt"); }) == "password" && why([&] { owner.manage({{"op","copy"},{"revision","old"},{"password","honey"}}); }) == "changed");
  Applicant last(temp.dir / "last", file("honey"));
  CHECK(last.ask(owner).at("challenge") == "ask");
  const auto prompt = owner.join_prompts().at(0);
  const SessionRequest request{prompt.at("id"), prompt.at("certificate"), "join"};
  CHECK(why([&] { owner.answer(request, true, "salt"); }) == "password" && last.ask(owner).at("challenge") == "ask");
  CHECK(owner.answer(request, true, "honey") && last.in(owner));
  std::puts("PASS a wrong password of the Hive changes nothing and says so");

  // Whoever shows the PIN lets someone in as well.
  configure(owner, "protected", "pin", "honey", "honey");
  Applicant more(temp.dir / "more", file("honey"));
  CHECK(more.ask(owner).at("challenge") == "pin");
  const auto hidden = owner.join_prompts().at(0);
  CHECK(hidden.at("rule") == "ask" && hidden.at("pin") == "");
  const SessionRequest wish{hidden.at("id"), hidden.at("certificate"), "join"};
  CHECK(why([&] { owner.answer(wish, true, "salt"); }) == "password" && owner.join_prompts().at(0).at("pin") == "");
  CHECK(owner.answer(wish, true, "honey") && owner.join_prompts().at(0).at("pin").get<std::string>().size() == 8 && more.ask(owner).at("challenge") == "pin");
  std::puts("PASS a PIN for the Hive needs its password first");
}

// What a PC doesn't have it can't do, and what it had before doesn't come back by itself.
static void left_out() {
  Pair pcs;
  pcs.owner.set_rule(pcs.guest.id(), "instant", "");
  {
    DesktopHost host(pcs.owner, none, "10.0.0.1", [] { return DesktopHost::Desktop::ready; });
    const auto seen = host.handle(pcs.guest.identity(), pcs.guest.synchronize(pcs.owner.id()));
    CHECK(seen.at("ok") == true && !seen.contains("screens") && !seen.contains("canPreview") && !seen.contains("screenMaker"));
    CHECK(host.handle(pcs.guest.identity(), {{"op","preview"},{"all",false}}) == Json({{"ok",false}}));
    CHECK(host.handle(pcs.guest.identity(), {{"op","open"},{"certificate",digest("one")}}) == Json({{"ok",false},{"feature","Host"},{"reason","missing"}}));
    CHECK(!host.viewers());
  }
  auto &pc = pcs.owner;
  const auto guest = pcs.guest.id();
  pc.allow(guest, "AI agents", true);
  pc.set_receive("Messenger", guest, 0);
  pc.keep_only({"AI agents", "Messenger", "Host"});
  CHECK(pc.may_use(guest, "AI agents") && pc.rule(guest) == "instant" && pc.rule("") == "instant");
  pc.keep_only({"Messenger"});
  CHECK(!pc.may_use(guest, "AI agents") && !pc.receive_mask("Messenger", guest) && pc.rule(guest) == "default" && pc.rule("") == "ask");
  pc.set_rule(guest, "block", "");
  pc.keep_only({});
  CHECK(pc.rule(guest) == "block" && !pc.receive_mask("Messenger", guest));
  std::puts("PASS a PC without Host shows and streams nothing, and removed features lose their permissions but keep what was blocked");
}

static void conflict() {
  Temp temp;
  const auto dir = temp.dir / "member";
  auto change = [](Device &pc, std::string join) {
    pc.manage({{"op","configure"},{"management","open"},{"managementPassword",nullptr},
               {"join",join},{"joinPassword",nullptr},{"password",""},{"admins",Json::array()},
               {"revision",pc.hive_info().at("revision")}});
  };
  {
    Pair pair;
    Device late(temp.dir / "late");
    auto file = pair.owner.prepare();
    late.activate(file);
    late.complete_join(pair.owner.id(), pair.owner.handle(late.identity(), late.join_request(pair.owner.id())));
    change(late, "ask");
    pair.owner.reconcile(late.id(), late.handle(pair.owner.identity(), pair.owner.synchronize(late.id())));
    pair.owner.allow(pair.guest.id(), "Files", true);
    CHECK(pair.owner.may_use(pair.guest.id(), "Files"));
    replace_invitation(pair.guest);
    pair.sync();
    for (auto pc : {&pair.owner, &pair.guest}) {
      const auto peer = pc == &pair.owner ? pair.guest.id() : pair.owner.id();
      const auto info = pc->hive_info();
      CHECK(info.at("disputedAuthor") && info.at("conflict") && info.at("choices").empty());
      CHECK(pc->member(peer) && !pc->reachable(peer) && !pc->may_use(peer, "Files", true));
      CHECK(!pc->stream_epoch(peer) && !pc->preview_epoch(peer) && !pc->allowed(peer));
      CHECK(pc->manage({{"op","startFresh"},{"root",info.at("root")},{"revision",info.at("revision")}}).at("ok"));
      CHECK(pc->paused() && pc->members().empty() && pc->hive_info().at("join") == "block");
    }
    std::puts("PASS invalidated policy author stops streams, previews and files on both PCs until explicit exit");
  }
  {
    Device first(dir), second(temp.dir / "second");
    auto file = first.prepare();
    first.activate(file);
    second.activate(file);
    second.complete_join(first.id(), first.handle(second.identity(), second.join_request(first.id())));
    second.reconcile(first.id(), first.handle(second.identity(), second.synchronize(first.id())));
    Json exit = {{"op","startFresh"},{"root",Invitation::read(file,release).root},{"revision",first.hive_info().at("revision")}};
    rejected([&] { first.manage(exit); });
    change(first, "ask");
    change(second, "pin");
    first.allow(second.id(), "Files", true);
    first.set_rule(second.id(), "ask", "");
    SessionRequest request{second.id(),digest("test"),"open"};
    CHECK(first.authorize(request,{}).at("challenge") == "ask");
    auto pending = first.stream_epoch(second.id());
    CHECK(pending);
    first.reconcile(second.id(),second.handle(first.identity(), first.synchronize(second.id())));
    CHECK(first.hive_info().at("conflict") && !first.stream_epoch(second.id()));
    CHECK(first.prompts().empty() && !first.answer(request,true));
    rejected([&] { first.manage(exit); });
    exit["revision"] = first.hive_info().at("revision");
    exit["root"] = second.id();
    rejected([&] { first.manage(exit); });
    exit["root"] = first.hive_info().at("root");
    CHECK(first.manage(exit).at("ok") == true);
    CHECK(first.members().empty() && first.paused() && first.rule(second.id()) == "default");
    CHECK(second.hive_info().at("conflict") && second.member(first.id()));
    CHECK(first.handle(second.identity(),second.synchronize(first.id())).at("ok") == false);
    rejected([&] { first.activate(file); });
  }
  Device fresh(dir);
  CHECK(fresh.paused() && fresh.members().empty() && fresh.hive_info().at("join") == "block");
  CHECK(fresh.hive_info().at("canManage") && !fresh.hive_info().at("conflict"));
  auto invite = fresh.prepare();
  Device other(temp.dir / "new");
  other.activate(invite);
  CHECK(fresh.handle(other.identity(),other.join_request(fresh.id())).at("ok") == false);
  std::puts("PASS conflicting policy stops prompts and explicit local exit creates an isolated blocked Hive");
}

static void sessions() {
  Temp temp;
  const auto a = temp.dir / "a", b = temp.dir / "b";
  Json file;
  std::string alice, bob;
  {
    Device origin(a);
    alice = origin.id();
    file = origin.prepare();
    CHECK(origin.prepare() == file && !origin.active());
    rejected([&] { Device locked(a); });
  }
  {
    Device origin(a);
    CHECK(origin.id() == alice && origin.activate(file));
    Transport server(origin.identity(), {"127.0.0.1"}, 0, 0, [&](auto key, const Json &body) {
      return origin.handle(key, body);
    });
    Endpoint endpoint{"127.0.0.1",server.port(),alice};
    {
      Device viewer(b);
      bob = viewer.id();
      CHECK(!viewer.activate(file) && viewer.invited_by(alice));
      CHECK(bob != alice && !origin.allowed(bob));
      rejected([&] { viewer.join_request(bob); });
      Transport client(viewer.identity(), {"127.0.0.1"}, 0, 0, {});
      // Lose the sponsor's answer, then close the joining process.
      CHECK(client.request(endpoint, alice, viewer.join_request(alice)).at("ok") == true);
      CHECK(!viewer.active());
    }
    Device viewer(b);
    CHECK(viewer.id() == bob && viewer.invited_by(alice));
    Transport client(viewer.identity(), {"127.0.0.1"}, 0, 0, [&](auto key, const Json &body) {
      return viewer.handle(key, body);
    });
    viewer.complete_join(alice, client.request(endpoint, alice, viewer.join_request(alice)));
    for (auto pc : {&viewer, &origin}) pc->set_rule("", "instant", "");
    CHECK(viewer.active() && viewer.allowed(alice) && origin.allowed(bob));
    CHECK(!origin.may_use(bob, "Files") && !origin.may_use(bob, "AI agents"));
    std::puts("PASS same invitation, interrupted admission, stable IDs and default rights");

    CHECK(!viewer.stream_epoch(alice) && !origin.stream_epoch(bob));
    viewer.reconcile(alice, client.request(endpoint, alice, viewer.synchronize(alice)));
    CHECK(viewer.stream_epoch(alice) && origin.stream_epoch(bob));
    {
      static std::atomic_bool unlocked = true;
      const auto engine = hosting(temp.dir);
      DesktopHost desktop(origin, engine, "127.0.0.1", [] {
        return unlocked.load() ? DesktopHost::Desktop::ready : DesktopHost::Desktop::waiting;
      });
      auto open = [&](const auto &op, const std::string &cert) {
        return desktop.handle(viewer.identity(), {{"op",op},{"certificate",cert}});
      };
      const auto unsupported = desktop.handle(viewer.identity(), {{"op","open"},{"certificate",digest("unsupported")},{"screens",{order()}}});
      CHECK(unsupported.at("reason") == "missing" && !desktop.viewers());
      desktop.set_rule("", "ask", "");
      CHECK(open("open", digest("inherited")).at("challenge") == "ask");
      desktop.set_rule(bob, "ask", "");
      CHECK(origin.prompts().empty() && open("poll", digest("inherited")).at("ok") == false);
      CHECK(open("open", digest("explicit")).at("challenge") == "ask");
      desktop.set_rule(bob, "password", "fixture");
      auto first = digest("first"), second = digest("second");
      CHECK(open("open", first).at("challenge") == "password");
      desktop.disconnect();
      CHECK(open("poll", first).at("ok") == false);
      desktop.set_rule(bob, "pin", "");
      CHECK(open("open", second).at("challenge") == "pin");
      desktop.set_rule(bob, "block", "");
      desktop.set_rule(bob, "pin", "");
      CHECK(open("poll", second).at("ok") == false && origin.prompts().empty());
      desktop.set_rule(bob, "default", "");
      CHECK(open("poll", first).at("ok") == false && open("renew", first).at("ok") == false);
      CHECK(desktop.viewers() == 0);
      std::puts("PASS cancelled and revoked startup polls cannot open a stream");
      const auto prior = digest("before lock");
      CHECK(open("open", prior).at("challenge") == "ask");
      unlocked = false;
      for (int i = 0; i < 60 && !origin.prompts().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
      CHECK(origin.prompts().empty());
      CHECK(open("open", digest("locked ask")) == Json({{"ok",false},{"desktopInactive",true}}) && origin.prompts().empty());
      unlocked = true;
      CHECK(open("poll", prior).at("ok") == false);
      desktop.set_rule(bob, "instant", "");
      unlocked = false;
      CHECK(open("open", digest("locked")) == Json({{"ok",false},{"desktopInactive",true}}));
      CHECK(!desktop.viewers() && !origin.paused());
      unlocked = true;
      std::puts("PASS session lock clears prompts, denies capture and preserves local policy");
      viewer.reconcile(alice, client.request(endpoint, alice, viewer.synchronize(alice)));
      // No bind address means no background worker can finish startup before the lock.
      DesktopHost starting(origin, engine, "");
      auto cold = [&](const char *op) {
        return starting.handle(viewer.identity(), {{"op",op},{"certificate",digest("cold")}});
      };
      const auto queued = cold("open");
      CHECK(queued.at("ok") == true && !queued.at("ready").get<bool>());
      starting.locked();
      CHECK(!starting.viewers() && !cold("poll").at("ok").get<bool>());
      CHECK(!cold("renew").at("ok").get<bool>());
      CHECK(cold("close").value("desktopInactive", false));
      CHECK(!cold("close").contains("desktopInactive"));
      auto retry = digest("retry");
      CHECK(open("open", retry).at("ok") == true);
      for (int i = 0; i < 100 && desktop.viewers(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
      CHECK(!desktop.viewers() && !open("poll", retry).at("ok").get<bool>());
      desktop.set_rule(bob, "default", "");
      std::puts("PASS cancelled cold host request leaves no lease");
    }
    SessionRequest request{bob, digest("session"), "open"};
    origin.set_rule("", "ask", "");
    CHECK(origin.authorize(request, {}).at("challenge") == "ask" && origin.answer(request, true));
    origin.set_rule(bob, "pin", "");
    CHECK(origin.authorize(request, {}).at("challenge") == "pin" && origin.prompts().size() == 1);
    auto pin = origin.prompts().front().pin;
    CHECK(pin.size() == 8 && origin.authorize(request, pin) == Json({{"ok",true}}));
    CHECK(origin.prompts().empty() && origin.authorize(request, {}).at("ok") == false);
    origin.set_rule(bob, "block", "");
    CHECK(!origin.allowed(bob) && origin.member(bob));
    origin.set_rule(bob, "default", "");
    CHECK(origin.authorize(request, {}).at("challenge") == "ask");
    origin.allow(bob, "Files", true);
    origin.set_rule(bob, "block", "");
    CHECK(origin.may_use(bob, "Files") && origin.prompts().empty() && !origin.answer(request, true));
    CHECK(!origin.allowed(bob));
    origin.pause(true);
    const auto invite = replace_invitation(viewer);
    rejected([&] { viewer.activate(file); });
    auto sync = client.request(endpoint, alice, viewer.synchronize(alice));
    viewer.reconcile(alice, sync);
    CHECK(origin.activate(invite));
    auto heads = sync.at("heads").get<std::set<std::string>>();
    CHECK(viewer.synchronize(alice, heads).at("copy").at("changes").empty());
    rejected([&] { origin.activate(file); });

    auto outsider = generate_key();
    CHECK(origin.handle(outsider.get(), {{"op","join"}, {"invitation",file}}).at("ok") == false);
    CHECK(origin.handle(outsider.get(), {{"op","sync"}, {"heads",heads}, {"copy",sync.at("copy")}}).at("ok") == false);
  }
  {
    Device origin(a), viewer(b);
    CHECK(origin.id() == alice && viewer.id() == bob && !origin.allowed(bob));
    CHECK(origin.rule("") == "ask" && origin.rule(bob) == "block");
    origin.pause(false);
    CHECK(!origin.allowed(bob));
    origin.set_rule(bob, "default", "");
    CHECK(origin.may_use(bob, "Files"));
    CHECK(origin.allowed(bob));
    origin.pause_hosting(2);
    CHECK(!origin.allowed(bob) && origin.may_use(bob, "Files") && !origin.paused());
    origin.pause_hosting(0);
    CHECK(origin.allowed(bob) && origin.rule("") == "ask");
    auto stale = viewer.synchronize(alice);
    replace_invitation(origin, bob);
    CHECK(!origin.member(bob) && !origin.allowed(bob));
    CHECK(origin.handle(viewer.identity(), stale).at("ok") == false);
    CHECK(origin.handle(viewer.identity(), {{"op","join"}, {"invitation",origin.prepare()}}).at("ok") == false);
    std::puts("PASS protected reload, independent rights, deltas, rotation, removal and stale sync");
  }
  {
    std::fstream data(b / "profile.bin", std::ios::binary | std::ios::in | std::ios::out);
    char byte;
    CHECK(data.get(byte));
    data.seekp(0);
    CHECK(data.put(char(byte ^ 1)));
  }
  rejected([&] { Device corrupted(b); });
  std::puts("PASS corrupt profile refused without silent replacement");
}

int main(int argc, char **argv) try {
  if (const fs::path self(argv[0]); self.stem() == "Remote") return stand_in_feature(self.parent_path());
  else if (self.stem() == "Runner") return 1;
  std::string_view suite = argc == 1 ? "all" : argv[1];
  if (suite == "--guest" || suite == "--guest=1" || suite == "--guest=2" || suite == "--guest=3") return guest();
  if (suite == "--companion" || suite == "--watched") {
    char file[MAX_PATH];
    CHECK(GetEnvironmentVariableA("CHUBBY_COMPANION", file, MAX_PATH));
    std::ofstream log(file, std::ios::app);
    log << "started" << std::endl;
    for (std::string line; std::getline(std::cin, line);) log << line << std::endl;
    return 0;
  }
  if (suite.starts_with("config/")) return stand_in_host(argv[1]);
  // CTest's resource lock cannot see a PowerShell suite using the same loopback ports.
  chubby::LocalHandle ports;
  if (suite == "all" || suite == "sessions" || suite == "ending" || suite == "ready" || suite == "retry") {
    ports.reset(CreateMutexW(nullptr, FALSE, L"Local\\ChubbyLight.StreamTest"));
    if (!ports || GetLastError() == ERROR_ALREADY_EXISTS) throw std::runtime_error("Cannot reserve the streaming ports for this test");
  }
  CHECK(argc <= 2 && (suite == "all" || suite == "sessions" || suite == "recovery" || suite == "timer" || suite == "conflict" ||
                      suite == "ending" || suite == "prompt" || suite == "ready" || suite == "features" ||
                      suite == "retry" || suite == "updates" || suite == "phones" || suite == "welcome" || suite == "pointer" || suite == "encoder" || suite == "channels"));
  if (suite == "all" || suite == "ending") ending_a_session();
  if (suite == "all" || suite == "ready") staying_ready();
  if (suite == "all" || suite == "prompt") abandoned_prompt();
  if (suite == "all" || suite == "features") { refused_features(); unchecked_features(); left_out(); }
  if (suite == "all" || suite == "retry") second_attempt();
  if (suite == "all" || suite == "pointer") game_pointer();
  if (suite == "all" || suite == "encoder") encoder_choice();
  if (suite == "all" || suite == "channels") channels();
  if (suite == "all" || suite == "sessions") { sessions(); preview_validation(); display_admission(); }
  if (suite == "all" || suite == "recovery") recovery();
  if (suite == "all" || suite == "timer") { hosting_timer(); host_options(); control_pipe(); moving_in(); }
  if (suite == "all" || suite == "conflict") conflict();
  if (suite == "all" || suite == "updates") updates();
  if (suite == "all" || suite == "phones") phones();
  if (suite == "all" || suite == "welcome") { welcome(); letting_in(); }
  return 0;
} catch (const std::exception &e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
