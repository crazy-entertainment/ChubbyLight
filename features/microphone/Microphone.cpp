// The feature "Microphone": the voice of whoever watches a PC arrives there as a microphone that every program can choose. The same
// program runs on both sides. On the PC that watches it is a companion of its streams, on the watched one a guest. The user's own
// microphone is only on while a program over there listens. While they watch, Windows there uses their voice by itself.
#include "Door.h"
#include "Sound.h"
#include "Talk.h"
#include "Text.h"
#include <newdev.h>
#include <shellapi.h>
#include <shlobj.h>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <thread>

using nlohmann::json;

namespace {
    // Steam brings a signed driver for a microphone, but only sets it up when it needs it itself.
    std::filesystem::path steam() {
        const auto file = place(FOLDERID_ProgramFilesCommonX86) / "Steam/drivers/Windows10/x64/SteamStreamingMicrophone.inf";
        std::error_code none;
        return std::filesystem::exists(file, none) ? file : std::filesystem::path();
    }

    // For the page in the launcher: the microphone that programs on this PC can choose, or whether there could be one.
    json state(bool setup) {
        sound::put_back();  // If a crash left something.
        json result{{"source",narrow(sound::selected(false))},{"destination",narrow(sound::selected(true))}};
        for (bool host : {false, true}) {
            auto &list = result[host ? "destinations" : "sources"] = json::array();
            for (const auto &e : sound::endpoints(host)) list.push_back({{"key",narrow(e.key)},{"name",narrow(e.name)}});
        }
        const auto cable = sound::cable();
        if (cable.speaker) {
            result["microphone"] = narrow(cable.name());
            try {
                if (!sound::matchingFormats(cable, setup)) result["mismatch"] = true;
            } catch (const sound::Problem &) {
                if (setup) result["mismatch"] = true;
            }
            return result;
        }
        result["steam"] = !steam().empty() && result["destination"] == "";
        return result;
    }

    // Only Windows' own question gives the rights for it, and only the user can answer that.
    void install() {
        if (!IsUserAnAdmin()) {
            const auto program = this_program();
            SHELLEXECUTEINFOW start{sizeof(start), SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC, nullptr, L"runas", program.c_str(), L"--install", nullptr, SW_HIDE};
            if (!ShellExecuteExW(&start) || !start.hProcess) return;
            const chubby::LocalHandle done(start.hProcess);
            WaitForSingleObject(done.get(), 120000);
            return;
        }
        // From here on with the rights of an administrator.
        BOOL restart = FALSE;
        if (const auto file = steam(); !file.empty()) DiInstallDriverW(nullptr, file.c_str(), 0, &restart);
    }

    // Whether somebody sits at this PC. Only what comes from a real mouse or keyboard counts, not what a watching PC sends.
    class Seat {
    public:
        static constexpr ULONGLONG patience = 5 * 60 * 1000;
        Seat() {
            // So far nobody has watched, so the last movement was someone here.
            LASTINPUTINFO before{sizeof(before)};
            if (GetLastInputInfo(&before)) used = GetTickCount64() - (GetTickCount() - before.dwTime);
            std::thread([this] {
                const auto window = CreateWindowW(L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
                const RAWINPUTDEVICE wanted[] = {{1, 2, RIDEV_INPUTSINK, window}, {1, 6, RIDEV_INPUTSINK, window}};  // Mouse and keyboard
                RegisterRawInputDevices(wanted, 2, sizeof(wanted[0]));
                for (MSG message; GetMessageW(&message, nullptr, 0, 0) > 0; DispatchMessageW(&message)) {
                    RAWINPUTHEADER from;
                    UINT size = sizeof(from);
                    if (message.message == WM_INPUT && GetRawInputData(reinterpret_cast<HRAWINPUT>(message.lParam), RID_HEADER, &from, &size, sizeof(from)) == sizeof(from) && from.hDevice)
                        used = GetTickCount64();
                }
            }).detach();
        }
        bool empty() const { return GetTickCount64() - used > patience; }

    private:
        std::atomic<ULONGLONG> used = GetTickCount64();
    };

    // On the watched PC. The service tells it about each channel of the one PC that watches, and whether it still does.
    class Guest {
    public:
        int run() {
            std::thread([this] { speak(); }).detach();
            for (std::string line; std::getline(std::cin, line);) {
                const auto order = json::parse(line);
                if (order.contains("watched")) watched = order.at("watched").get<bool>();
                const auto channel = order.value("channel", std::string{});
                if (!channel.empty()) std::thread([this, channel] { serve({channel.begin(), channel.end()}); }).detach();
            }
            sound::put_back();
            ExitProcess(0);  // Threads may still wait for the other PC.
        }

    private:
        sound::Voice voice;
        const Seat seat;
        std::atomic<bool> watched = false, heard = false;
        std::atomic<bool> offered = false;  // Whether there is a microphone on the other PC at all.
        std::atomic<ULONGLONG> lost = 0;    // When the connection broke. It usually comes back within seconds.
        std::mutex mutex;
        std::shared_ptr<Talk> talk;

        void serve(const std::wstring &channel) {
            auto pipe = chubby::LocalPipe::connect(channel);
            if (!pipe) return;
            const auto mine = std::make_shared<Talk>(std::move(pipe));
            try {
                {
                    const std::lock_guard lock(mutex);
                    if (talk) talk->end();  // The other PC came back after the connection broke.
                    talk = mine;
                    lost = 0;
                    mine->say({{"listening",heard.load()}});
                }
                for (;;) {
                    const auto line = mine->hear();
                    if (line.contains("microphone")) {
                        offered = line.at("microphone").get<bool>();
                        continue;
                    }
                    const auto size = line.at("voice").get<size_t>();
                    if (size > 100 * sound::piece * 2) throw std::runtime_error("That is no voice");
                    std::string bytes(size, '\0');
                    for (size_t at = 0; at < size;) at += mine->take(bytes.data() + at, size - at);
                    voice.add(bytes);
                }
            } catch (const std::exception &) { /* It left, or said nonsense. Either way this connection is over. */ }
            const std::lock_guard lock(mutex);
            if (talk != mine) return;
            talk.reset();
            lost = GetTickCount64();
        }

        // Looks a few times a second whether anybody listens. Only then it opens the cable and asks for the voice.
        void speak() {
            std::thread speaker;
            bool chosen = false;
            for (int round = 0;; ++round, Sleep(200)) {
                bool now = false;
                sound::Cable cable;
                try {
                    cable = sound::cable();
                    now = watched && cable.speaker && sound::listening(*cable.microphone.Get());
                    if (lost && GetTickCount64() - lost > 10000) offered = false;
                    if (watched && offered) {
                        if (!chosen && cable.speaker) chosen = sound::choose(cable, seat.empty());
                    } else if (chosen || round % 10 == 0) {
                        // Also what an earlier program here had no time for.
                        sound::put_back();
                        chosen = false;
                    }
                } catch (const sound::Problem &) { /* The devices are changing. */ }
                if (now == heard) continue;
                heard = now;
                if (speaker.joinable()) speaker.join();
                if (now) speaker = std::thread([this] {
                    while (heard) try {
                        if (const auto cable = sound::cable(); cable.speaker) voice.speak(cable, heard);
                        else Sleep(500);
                    } catch (const sound::Problem &) { Sleep(500); /* The driver is being replaced, for example. */ }
                });
                const std::lock_guard lock(mutex);
                try { if (talk) talk->say({{"listening",now}}); } catch (const Talk::Gone &) { /* The next channel begins with it. */ }
            }
        }
    };

    // On the PC that watches, for all its streams.
    class Companion {
    public:
        Companion(std::wstring installation, bool tested) : service(std::move(installation)), installed(!tested) {}

        int run() {
            for (std::string line; std::getline(std::cin, line);) {
                const auto order = json::parse(line);
                const std::lock_guard lock(mutex);
                watched.clear();
                for (const auto &stream : order.at("watching")) {
                    const auto peer = stream.at("peer").get<std::string>();
                    watched.insert(peer);
                    if (known.insert(peer).second) std::thread([this, peer] { accompany(peer); }).detach();
                }
                for (const auto &[peer, talk] : talks) if (!watched.contains(peer)) talk->end();
                if (watched.empty()) break;
            }
            ExitProcess(0);
        }

    private:
        const std::wstring service;
        const bool installed;
        std::mutex mutex;
        std::set<std::string> watched, known;
        std::map<std::string, std::shared_ptr<Talk>> talks;

        void accompany(const std::string &peer) {
            for (;; Sleep(1000)) {
                try {
                    if (const std::lock_guard lock(mutex); !watched.contains(peer)) continue;
                    const auto talk = std::make_shared<Talk>(knock(service, installed));
                    if (const std::lock_guard lock(mutex); watched.contains(peer)) talks[peer] = talk;
                    else continue;
                    talk->say({{"to",peer},{"feature","Microphone"}});
                    if (talk->hear().at("ok") == true) converse(*talk);
                    else Sleep(15000);  // Switched off or not there. That rarely changes during a stream.
                } catch (const std::exception &) { /* Again in a moment. */ }
                const std::lock_guard lock(mutex);
                talks.erase(peer);
            }
        }

        static void converse(Talk &talk) {
            std::atomic<bool> wanted = false, over = false;
            std::thread speaker([&] {
                std::optional<bool> told;
                for (int round = 0; !over; ++round, Sleep(50)) {
                    if (!wanted && round % 40) continue;
                    try {
                        const auto device = sound::microphone();
                        if (told != !!device) talk.say({{"microphone",!!device}});
                        told = !!device;
                        if (!device) throw sound::Problem(E_NOTFOUND);
                        if (wanted) sound::hear(*device.Get(), wanted, [&](const std::string &bytes) { talk.give(json{{"voice",bytes.size()}}.dump() + "\n" + bytes); });
                    } catch (const sound::Problem &problem) {
                        if (problem.code == E_ACCESSDENIED) explain();
                        for (int i = 0; i < 40 && wanted; ++i) Sleep(50);
                    } catch (const Talk::Gone &) {
                        talk.end();  // A piece may be missing. A new connection starts clean.
                        return;
                    }
                }
            });
            try { for (;;) wanted = talk.hear().at("listening").get<bool>(); }
            catch (const std::exception &) { /* The stream is over, or the connection broke. */ }
            over = true;
            wanted = false;
            talk.end();
            speaker.join();
        }

        static void explain() {
            static std::once_flag once;
            std::call_once(once, [] {
                std::thread([] {
                    MessageBoxW(nullptr, L"Windows doesn't let programs use your microphone, so nobody can hear you on the other PC.\n\n"
                                         L"You can allow it in Windows under Settings, Privacy & security, Microphone.", L"ChubbyLight", MB_ICONINFORMATION | MB_SETFOREGROUND);
                }).detach();
            });
        }
    };
}

int wmain(int argc, wchar_t **argv) try {
    if (argc < 2) return 1;
    const std::wstring_view what = argv[1];
    if (what == L"--install" && !sound::cable().speaker) {
        if (IsUserAnAdmin()) install();
        else sound::keep_choice(install);
    }
    const bool source = what.starts_with(L"--source="), destination = what.starts_with(L"--destination=");
    if (source || destination) sound::selectInput(destination, std::wstring(what.substr(what.find(L'=') + 1)));
    if (source || destination || what == L"--install" || what == L"--check") {
        std::cout << state(what == L"--install").dump() << std::endl;
        return 0;
    }
    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE) return 1;
    if (what == L"--guest") return Guest().run();
    const auto tested = _wgetenv(L"CHUBBY_INSTALLATION");
    return Companion(tested ? tested : installation(), tested != nullptr).run();
} catch (const std::exception &) { return 1; }
