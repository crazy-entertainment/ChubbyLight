// The microphone of the feature "Microphone" with a tone instead of a voice. The test plays the service and the other PC, and listens
// like Discord would. Nobody hears it. This PC needs Steam's microphone or VB-CABLE. microphone-test.exe <Microphone.exe>
// Add --cable to test only the virtual device at the user's current volume, without opening their real microphone.
#include <initguid.h>
#include "Sound.h"
#include "PolicyConfig.h"
#include "Talk.h"
#include <endpointvolume.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <timeapi.h>

using nlohmann::json;
using chubby::LocalPipe;
#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed, line " + std::to_string(__LINE__) + ": " #test); } while (0)

static double now() {
    LARGE_INTEGER count, second;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&second);
    return 1000.0 * double(count.QuadPart) / double(second.QuadPart);
}

// The feature's program, with orders on its input as from the service.
struct Program {
    chubby::LocalHandle process, orders;
    Program(const std::wstring &file, const wchar_t *argument) {
        SECURITY_ATTRIBUTES shared{sizeof(shared), nullptr, TRUE};
        HANDLE in, out;
        CHECK(CreatePipe(&in, &out, &shared, 0));
        SetHandleInformation(out, HANDLE_FLAG_INHERIT, 0);
        orders.reset(out);
        const chubby::LocalHandle its(in);
        STARTUPINFOW start{sizeof(start)};
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = in;
        auto line = L"\"" + file + L"\" " + argument;
        PROCESS_INFORMATION child{};
        CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &child));
        CloseHandle(child.hThread);
        process.reset(child.hProcess);
    }
    ~Program() { TerminateProcess(process.get(), 0); }
    void order(const json &what) const {
        const auto line = what.dump() + "\n";
        DWORD count;
        CHECK(WriteFile(orders.get(), line.data(), DWORD(line.size()), &count, nullptr));
    }
    bool running() const { return WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT; }
};

static std::unique_ptr<Talk> channel(const Program &guest) {
    static int count = 0;
    const auto name = "MicrophoneTest." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(++count);
    auto pipe = LocalPipe::create({name.begin(), name.end()}, L"S-1-1-0");
    guest.order({{"channel",name}});
    CHECK(pipe && pipe->accept(5000));
    return std::make_unique<Talk>(std::move(pipe));
}

// A program that records from the cable, and what it heard.
class Listener {
public:
    explicit Listener(IMMDevice &device) : thread([this, &device] {
        sound::hear(device, wanted, [this](const std::string &bytes) {
            const std::lock_guard lock(mutex);
            double loudest = 0;
            for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
                const auto sample = *reinterpret_cast<const short *>(bytes.data() + i) / 32768.0;
                samples.push_back(sample);
                loudest = std::max(loudest, std::abs(sample));
            }
            if (loudest > 0.05) last = now();
            if (loudest > 0.05 && !first) first = last.load();
        });
    }) {}
    ~Listener() { wanted = false; thread.join(); }
    // How much of the last quarter of a second is this tone, and how loud it is.
    std::pair<double, double> tone(double pitch) {
        const std::lock_guard lock(mutex);
        constexpr size_t count = sound::rate / 4;
        if (samples.size() < count) return {};
        double power = 0, x = 0, y = 0, loud = 0;
        for (size_t i = 0; i < count; ++i) {
            const double v = samples[samples.size() - count + i], at = double(i) * 2 * 3.14159265358979 * pitch / sound::rate;
            power += v * v, x += v * std::cos(at), y += v * std::sin(at), loud = std::max(loud, std::abs(v));
        }
        return {power ? 2 * (x * x + y * y) / count / power : 0, loud};
    }
    std::atomic<double> first = 0, last = 0;

private:
    std::atomic<bool> wanted = true;
    std::mutex mutex;
    std::vector<double> samples;
    std::thread thread;
};

// Compensate only for attenuation by the two Windows sliders, never for the measured result.
static double testLevel(const sound::Cable &cable) {
    double db = 0;
    for (const auto &device : {cable.speaker, cable.microphone}) {
        sound::ComPtr<IAudioEndpointVolume> volume;
        CHECK(SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &volume)));
        float level;
        CHECK(SUCCEEDED(volume->GetMasterVolumeLevel(&level)));
        db += level;
    }
    const double level = 0.25 * std::pow(10.0, -std::min(db, 0.0) / 20);
    std::printf("Windows sliders %.2f dB, test input %.3f\n", db, level);
    CHECK(level < 1.0);
    return level;
}

static void sing(Talk &talk, double pitch, int pieces, bool in_time = true, double level = 0.25) {
    static long long at = 0;
    const double start = now();
    for (int n = 0; n < pieces; ++n) {
        std::string bytes(sound::piece * 2, '\0');
        for (int i = 0; i < sound::piece; ++i) reinterpret_cast<short *>(bytes.data())[i] = short(32768 * level * std::sin(double(at++) * 2 * 3.14159265358979 * pitch / sound::rate));
        talk.give(json{{"voice",bytes.size()}}.dump() + "\n" + bytes);
        while (in_time && now() < start + (n + 1) * 10) Sleep(1);
    }
}

// Which microphone Windows uses by itself. Whatever the test does with it, in the end it is the same as before.
class Default {
public:
    Default() {
        CHECK(SUCCEEDED(CoCreateInstance(__uuidof(CPolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy))));
        for (const auto role : {eConsole, eMultimedia, eCommunications}) {
            before[role] = now(role);
            CHECK(!before[role].empty());
        }
    }
    ~Default() {
        for (const auto role : {eConsole, eMultimedia, eCommunications})
            if (FAILED(policy->SetDefaultEndpoint(before[role].c_str(), role))) std::fputs("Could not restore microphone\n", stderr);
    }
    static std::wstring now(ERole role = eConsole) {
        sound::ComPtr<IMMDevice> device;
        wchar_t *id = nullptr;
        if (FAILED(devices()->GetDefaultAudioEndpoint(eCapture, role, &device)) || FAILED(device->GetId(&id))) return {};
        const std::wstring name = id;
        CoTaskMemFree(id);
        return name;
    }
    void set(const std::wstring &id) const {
        for (const auto role : {eConsole, eMultimedia, eCommunications}) CHECK(SUCCEEDED(policy->SetDefaultEndpoint(id.c_str(), role)));
    }
    // One that isn't the cable.
    static sound::ComPtr<IMMDevice> other(const std::wstring &cable) {
        sound::ComPtr<IMMDeviceCollection> list;
        UINT count = 0;
        devices()->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &list);
        list->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            sound::ComPtr<IMMDevice> device;
            wchar_t *id = nullptr;
            if (FAILED(list->Item(i, &device)) || FAILED(device->GetId(&id))) continue;
            const bool same = cable == id;
            CoTaskMemFree(id);
            if (!same) return device;
        }
        return nullptr;
    }
    static bool becomes(const std::wstring &id) {
        for (int i = 0; i < 40; ++i, Sleep(50)) if (now() == id) return true;
        return false;
    }

private:
    std::wstring before[ERole_enum_count];
    sound::ComPtr<IPolicyConfig> policy;
    static sound::ComPtr<IMMDeviceEnumerator> devices() {
        sound::ComPtr<IMMDeviceEnumerator> all;
        CHECK(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))));
        return all;
    }
};

static std::wstring id_of(IMMDevice &device) {
    wchar_t *id = nullptr;
    CHECK(SUCCEEDED(device.GetId(&id)));
    const std::wstring name = id;
    CoTaskMemFree(id);
    return name;
}

static void chooses(const std::wstring &file, const sound::Cable &cable) {
    const auto own = id_of(*cable.microphone.Get());
    const auto user = Default::other(own);
    if (!user) { std::puts("This PC has no other microphone, so nothing had to be chosen"); return; }
    const auto theirs = id_of(*user.Get());
    const Default kept;
    kept.set(theirs);
    CHECK(Default::becomes(theirs));
    {
        const Program guest(file, L"--guest");
        guest.order({{"watched",true}});
        auto talk = channel(guest);
        talk->say({{"microphone",false}});
        Sleep(700);
        CHECK(Default::now() == theirs);  // Nobody would hear anything.
        talk->say({{"microphone",true}});
        CHECK(Default::becomes(own));
        const auto still = sound::microphone();
        CHECK(still && id_of(*still.Get()) == theirs);  // For the streams of this PC to others.
        guest.order({{"watched",false}});
        CHECK(Default::becomes(theirs));
        std::puts("PASS Windows uses the voice while someone watches, and the user's own microphone again afterwards");
        // Someone at this PC is talking.
        {
            Listener busy(*user.Get());
            Sleep(300);
            guest.order({{"watched",true}});
            Sleep(900);
            // Without anybody at the PC for five minutes it would be a call that nobody speaks in.
            LASTINPUTINFO last{sizeof(last)};
            GetLastInputInfo(&last);
            const bool deserted = GetTickCount() - last.dwTime > 5 * 60 * 1000;
            std::printf("somebody %s at this PC\n", deserted ? "isn't" : "is");
            CHECK(Default::now() == (deserted ? own : theirs));
        }
        CHECK(Default::becomes(own));
        // The user chooses by hand. That stays.
        kept.set(theirs);
        Sleep(900);
        CHECK(Default::now() == theirs);
        guest.order({{"watched",false}});
        Sleep(500);
        CHECK(Default::now() == theirs);
        guest.order({{"watched",true}});
        CHECK(Default::becomes(own));
        std::puts("PASS it never takes the microphone away from someone who talks or has chosen it");
    }
    // The program was killed just now, as if it had crashed. The next one cleans up, also for someone without a microphone.
    CHECK(Default::now() == own);
    {
        const Program next(file, L"--guest");
        CHECK(Default::becomes(theirs));
        // Two people watch. The first to leave takes nothing away from the other, and a choice by hand counts for both.
        const Program second(file, L"--guest");
        for (const auto one : {&next, &second}) one->order({{"watched",true}});
        const auto first_talk = channel(next), second_talk = channel(second);
        first_talk->say({{"microphone",true}});
        CHECK(Default::becomes(own));
        second_talk->say({{"microphone",true}});
        Sleep(600);
        kept.set(theirs);
        Sleep(900);
        CHECK(Default::now() == theirs);
        kept.set(own);
        next.order({{"watched",false}});
        Sleep(1200);
        CHECK(Default::now() == own);
        second.order({{"watched",false}});
        CHECK(Default::becomes(theirs));
        std::puts("PASS two people watch, and each leaves everything as it should be");
        next.order({{"watched",true}});
        CHECK(Default::becomes(own));
    }
    CHECK(Default::now() == own);
    { const Program check(file, L"--check"); WaitForSingleObject(check.process.get(), 5000); }
    CHECK(Default::becomes(theirs));
    std::puts("PASS a crash leaves nothing behind");
}

int wmain(int argc, wchar_t **argv) try {
    const bool cableOnly = argc == 3 && std::wstring_view(argv[2]) == L"--cable";
    CHECK(argc == 2 || cableOnly);
    const std::wstring file = std::filesystem::absolute(argv[1]);
    timeBeginPeriod(1);
    const auto cable = sound::cable();
    if (!cable.speaker) { std::puts("This PC has neither Steam's microphone nor VB-CABLE, so nothing was tested"); return 2; }
    CHECK(!sound::listening(*cable.microphone.Get()));  // Close whatever records from it first.
    if (cableOnly) CHECK(sound::matchingFormats(cable));
    const auto level = cableOnly ? testLevel(cable) : 0.25;
    {
        const Program guest(file, L"--guest");
        guest.order({{"watched",true}});
        auto talk = channel(guest);
        CHECK(talk->hear().at("listening") == false);
        auto ear = std::make_unique<Listener>(*cable.microphone.Get());
        CHECK(talk->hear().at("listening") == true);
        std::puts("PASS it only asks for a voice when a program listens");
        const double begun = now();
        sing(*talk, 440, 100, true, level);
        const auto [pure, loud] = ear->tone(440);
        std::printf("the tone came after %.0f ms, %.0f %% pure, loudness %.2f of 0.25\n", ear->first - begun, pure * 100, loud);
        CHECK(pure > 0.95 && loud > 0.2 && loud < 0.3 && ear->first - begun < 250);
        std::puts("PASS a voice arrives clean and as loud as it was");
        // The network stops for a second and then brings everything at once.
        Sleep(1000);
        sing(*talk, 440, 100, false);
        sing(*talk, 880, 60);
        const double ended = now();
        CHECK(ear->tone(880).first > 0.95);
        Sleep(600);
        std::printf("after a break of the network the voice lags %.0f ms behind\n", ear->last - ended);
        CHECK(ear->last - ended < 250);
        std::puts("PASS after a break it goes on with what is new");
        // Nonsense ends the connection, not the program. A new channel takes over.
        talk->say({{"voice",100000000}});
        try { for (;;) (void)talk->hear(); } catch (const Talk::Gone &) { /* As it should. */ }
        talk = channel(guest);
        CHECK(guest.running() && talk->hear().at("listening") == true);
        sing(*talk, 660, 60);
        CHECK(ear->tone(660).first > 0.95);
        std::puts("PASS nonsense only ends the connection, and the next one goes on");
        guest.order({{"watched",false}});
        CHECK(talk->hear().at("listening") == false);
        guest.order({{"watched",true}});
        CHECK(talk->hear().at("listening") == true);
        ear.reset();
        CHECK(talk->hear().at("listening") == false);
        std::puts("PASS it stops with the stream and with the last program that listens");
    }
    if (cableOnly) return 0;
    {
        const auto name = L"MicrophoneTest" + std::to_wstring(GetCurrentProcessId());
        SetEnvironmentVariableW(L"CHUBBY_INSTALLATION", name.c_str());
        auto pipe = LocalPipe::create(L"Features." + name, L"S-1-1-0", nullptr, true);
        const Program companion(file, L"--companion");
        companion.order({{"self","me"},{"watching",{{{"peer","one"},{"windows",{1}}}}}});
        CHECK(pipe && pipe->accept(5000));
        Talk talk(std::move(pipe));
        const auto wish = talk.hear();
        CHECK(wish.at("to") == "one" && wish.at("feature") == "Microphone");
        talk.say({{"ok",true}});
        CHECK(talk.hear().at("microphone") == (sound::microphone() != nullptr));
        std::atomic<int> pieces = 0;
        std::thread reader([&] {
            try {
                for (;;) {
                    std::string bytes(talk.hear().at("voice").get<size_t>(), '\0');
                    for (size_t at = 0; at < bytes.size();) at += talk.take(bytes.data() + at, bytes.size() - at);
                    if (bytes.size() == sound::piece * 2) ++pieces;
                }
            } catch (const Talk::Gone &) { /* The stream is over. */ }
        });
        Sleep(700);
        CHECK(!pieces);
        const bool there = sound::microphone() != nullptr;
        talk.say({{"listening",true}});
        Sleep(1500);
        const int heard = pieces;
        talk.say({{"listening",false}});
        Sleep(300);
        const int after = pieces;
        Sleep(500);
        std::printf("this PC %s, %d pieces of its sound came in 1.5 seconds\n", there ? "has a microphone" : "has no microphone", heard);
        CHECK((there ? heard > 80 : !heard) && pieces == after && companion.running());
        companion.order({{"self","me"},{"watching",json::array()}});
        CHECK(WaitForSingleObject(companion.process.get(), 3000) == WAIT_OBJECT_0);
        reader.join();
        std::puts("PASS the user's microphone is only on while someone over there listens, and off with the stream");
    }
    chooses(file, cable);
    return 0;
} catch (const std::exception &error) { std::printf("FAIL %s\n", error.what()); return 1; }
