#include <initguid.h>
#include "Sound.h"
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include "Place.h"
#include "PolicyConfig.h"  // From Sunshine.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>

namespace sound {
namespace {
void check(HRESULT result) { if (FAILED(result)) throw Problem(result); }

ComPtr<IMMDeviceEnumerator> devices() {
    // Every thread that uses sound comes by here first.
    static thread_local const struct Com { Com() { (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED); } } com;
    ComPtr<IMMDeviceEnumerator> all;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)));
    return all;
}

std::wstring text(IMMDevice *device, const PROPERTYKEY &key) {
    ComPtr<IPropertyStore> about;
    PROPVARIANT value;
    PropVariantInit(&value);
    std::wstring result;
    if (device && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &about)) && SUCCEEDED(about->GetValue(key, &value)) && value.vt == VT_LPWSTR) result = value.pwszVal;
    PropVariantClear(&value);
    return result;
}

std::wstring id(IMMDevice *device) {
    wchar_t *name = nullptr;
    if (!device || FAILED(device->GetId(&name))) return {};
    const std::wstring result = name;
    CoTaskMemFree(name);
    return result;
}

// The driver's own name. Windows translates the rest.
constexpr const wchar_t *drivers[] = {L"Steam Streaming Microphone", L"VB-Audio Virtual Cable"};

ComPtr<IMMDevice> side(IMMDeviceEnumerator &all, EDataFlow flow, const wchar_t *driver) {
    ComPtr<IMMDeviceCollection> list;
    check(all.EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &list));
    UINT count = 0;
    check(list->GetCount(&count));
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (SUCCEEDED(list->Item(i, &device)) && text(device.Get(), PKEY_DeviceInterface_FriendlyName) == driver) return device;
    }
    return nullptr;
}

ComPtr<IAudioClient> open(IMMDevice &device, const WAVEFORMATEX &format, DWORD flags, int milliseconds) {
    ComPtr<IAudioClient> client;
    check(device.Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client));
    check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                             milliseconds * 10000LL, 0, &format, nullptr));
    return client;
}

// Windows can make a cable many times louder on its way. Both sliders together should change nothing. Only if they make it quieter
// than it was, someone wanted that.
float strength(const Cable &cable) {
    float all = 0;
    for (const auto &device : {cable.speaker, cable.microphone}) {
        ComPtr<IAudioEndpointVolume> volume;
        float level = 0;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &volume)) && SUCCEEDED(volume->GetMasterVolumeLevel(&level))) all += level;
    }
    return std::min(1.0f, std::pow(10.0f, -all / 20));
}
}

namespace {
using Choice = std::array<std::wstring, 6>;  // Speaker and microphone, each for the three roles that Windows knows.
constexpr int microphones = 3;               // Where those begin.

Choice choice() {
    const auto all = devices();
    Choice chosen;
    for (int i = 0; i < 6; ++i) {
        ComPtr<IMMDevice> device;
        all->GetDefaultAudioEndpoint(i < microphones ? eRender : eCapture, ERole(i % 3), &device);
        chosen[i] = id(device.Get());
    }
    return chosen;
}

void set(const std::wstring &device, int role) {
    ComPtr<IPolicyConfig> policy;
    check(CoCreateInstance(__uuidof(CPolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy)));
    check(policy->SetDefaultEndpoint(device.c_str(), ERole(role % 3)));
}

// The note about the user's own choice: the process that changed it, and the three microphones.
constexpr auto place = L"Software\\ChubbyLight", note = L"Microphone before", later = L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce";

std::vector<std::wstring> noted() {
    wchar_t text[2048];
    DWORD size = sizeof(text);
    if (RegGetValueW(HKEY_CURRENT_USER, place, note, RRF_RT_REG_SZ, nullptr, text, &size)) return {};
    std::vector<std::wstring> parts(1);
    for (const wchar_t *at = text; *at; ++at) if (*at == L'|') parts.emplace_back(); else parts.back() += *at;
    return (parts.size() == 4 || parts.size() == 5) ? parts : std::vector<std::wstring>();
}

void write(const wchar_t *key, const wchar_t *name, const std::wstring &text) {
    if (RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, text.c_str(), DWORD((text.size() + 1) * 2))) throw Problem(E_FAIL);
}
}

std::wstring Cable::name() const { return text(microphone.Get(), PKEY_Device_FriendlyName); }

static const wchar_t *setting(bool virtualInput) {
    return virtualInput ? L"Voice destination" : L"Voice source";
}

std::wstring selected(bool virtualInput) {
    wchar_t key[1024]{};
    DWORD size = sizeof(key);
    const auto error = RegGetValueW(HKEY_CURRENT_USER, place, setting(virtualInput), RRF_RT_REG_SZ, nullptr, key, &size);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
    if (error) throw Problem(E_FAIL);
    return key;
}

std::vector<Endpoint> endpoints(bool virtualInput) {
    const auto all = devices();
    std::vector<Endpoint> result;
    ComPtr<IMMDeviceCollection> list;
    check(all->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &list));
    UINT count = 0;
    check(list->GetCount(&count));
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(list->Item(i, &device))) continue;
        const auto driver = text(device.Get(), PKEY_DeviceInterface_FriendlyName);
        const auto match = std::ranges::find(drivers, driver);
        if (driver.empty() || (match != std::end(drivers)) != virtualInput) continue;
        if (virtualInput && !side(*all.Get(), eRender, *match)) continue;
        const auto key = id(device.Get());
        if (!key.empty()) result.push_back({key, text(device.Get(), PKEY_Device_FriendlyName)});
    }
    return result;
}

bool selectInput(bool virtualInput, const std::wstring &key) {
    if (!key.empty() && (virtualInput || key != L"off") &&
        !std::ranges::any_of(endpoints(virtualInput), [&](const Endpoint &e) { return e.key == key; })) return false;
    write(place, setting(virtualInput), key);
    return true;
}

Cable cable() {
    const auto all = devices();
    // An active session keeps its original route through recovery, even after a preference change.
    const auto saved = noted();
    const auto preferred = saved.size() == 5 ? saved.back() : selected(true);
    for (const auto driver : drivers) {
        Cable found{side(*all.Get(), eRender, driver), side(*all.Get(), eCapture, driver)};
        if (found.speaker && found.microphone && (preferred.empty() || id(found.microphone.Get()) == preferred)) return found;
    }
    return {};
}

bool matchingFormats(const Cable &cable, bool repair) {
    if (text(cable.microphone.Get(), PKEY_DeviceInterface_FriendlyName) != drivers[0]) return true;
    ComPtr<IPolicyConfig> policy;
    check(CoCreateInstance(__uuidof(CPolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy)));
    const auto format = [&](IMMDevice *device) {
        WAVEFORMATEX *value = nullptr;
        check(policy->GetDeviceFormat(id(device).c_str(), FALSE, &value));
        return std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)>(value, CoTaskMemFree);
    };
    const auto from = format(cable.speaker.Get()), to = format(cable.microphone.Get());
    if (from->cbSize == to->cbSize && !std::memcmp(from.get(), to.get(), sizeof(WAVEFORMATEX) + from->cbSize)) return true;
    if (!repair || listening(*cable.microphone.Get())) return false;
    WAVEFORMATEXTENSIBLE effects{};
    check(policy->SetDeviceFormat(id(cable.microphone.Get()).c_str(), from.get(), &effects.Format));
    return matchingFormats(cable);
}

bool listening(IMMDevice &microphone) {
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> list;
    check(microphone.Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager));
    check(manager->GetSessionEnumerator(&list));
    int count = 0;
    check(list->GetCount(&count));
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> session;
        AudioSessionState state;
        if (SUCCEEDED(list->GetSession(i, &session)) && SUCCEEDED(session->GetState(&state)) && state == AudioSessionStateActive) return true;
    }
    return false;
}

namespace {
// Whether another one of our programs has made the choice and still looks after it.
bool elsewhere(const std::vector<std::wstring> &before) {
    if (before.empty()) return false;
    const auto process = std::wcstoul(before[0].c_str(), nullptr, 10);
    if (process == GetCurrentProcessId()) return false;
    const std::unique_ptr<void, decltype(&CloseHandle)> other(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process), CloseHandle);
    wchar_t file[32768]{};
    DWORD size = DWORD(std::size(file));
    // Windows gives a number to another program sooner or later.
    return other && WaitForSingleObject(other.get(), 0) == WAIT_TIMEOUT && QueryFullProcessImageNameW(other.get(), 0, file, &size) &&
           std::wstring_view(file).ends_with(L"\\Microphone.exe");
}

// If nothing else does, the next sign-in puts it back.
void remind() {
    write(later, L"ChubbyLight microphone", L"\"" + this_program().wstring() + L"\" --check");
}
}

bool choose(const Cable &cable, bool deserted) {
    const auto before = choice();
    const auto own = id(cable.microphone.Get());
    if (before[microphones] == own || elsewhere(noted())) return false;
    const auto all = devices();
    for (int i = microphones; i < 6 && !deserted; ++i) {
        ComPtr<IMMDevice> theirs;
        if (!before[i].empty() && before[i] != own && SUCCEEDED(all->GetDevice(before[i].c_str(), &theirs)) && listening(*theirs.Get())) return false;
    }
    write(place, note, std::to_wstring(GetCurrentProcessId()) + L"|" + before[3] + L"|" + before[4] + L"|" + before[5] + L"|" + own);
    remind();
    for (int i = microphones; i < 6; ++i) set(own, i);
    return true;
}

void put_back() {
    const auto before = noted();
    if (before.empty() || elsewhere(before)) return;
    const auto now = choice();
    const auto own = before.size() == 5 ? before.back() : id(cable().microphone.Get());
    // Right after the sign-in, or while something is unplugged, it may not work yet.
    bool done = !own.empty();
    for (int i = 0; i < 3 && done; ++i) if (now[microphones + i] == own && !before[i + 1].empty()) try { set(before[i + 1], i); } catch (const Problem &) { done = false; }
    if (!done) return remind();
    RegDeleteKeyValueW(HKEY_CURRENT_USER, place, note);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, later, L"ChubbyLight microphone");
}

void keep_choice(const std::function<void()> &change) {
    const auto before = choice();
    change();
    // Windows takes a few seconds until it is done with a new device.
    for (int round = 0; round < 10; ++round) {
        Sleep(500);
        const auto after = choice();
        for (int i = 0; i < 6; ++i) if (!before[i].empty() && after[i] != before[i]) set(before[i], i);
    }
}

// Never a cable. Its voice comes from another PC, and could go round in a circle.
ComPtr<IMMDevice> microphone() {
    const auto all = devices();
    const auto source = selected(false);
    if (!source.empty()) {
        // Never fall through to another microphone when the selected one is disconnected.
        if (source == L"off") return nullptr;
        ComPtr<IMMDevice> device;
        if (FAILED(all->GetDevice(source.c_str(), &device))) return nullptr;
        ComPtr<IMMEndpoint> endpoint;
        EDataFlow flow{};
        DWORD state = 0;
        if (FAILED(device.As(&endpoint)) || FAILED(endpoint->GetDataFlow(&flow)) || flow != eCapture ||
            FAILED(device->GetState(&state)) || state != DEVICE_STATE_ACTIVE) return nullptr;
        const auto driver = text(device.Get(), PKEY_DeviceInterface_FriendlyName);
        if (driver.empty() || std::ranges::find(drivers, driver) != std::end(drivers)) return nullptr;
        return device;
    }
    for (const auto role : {eConsole, eCommunications}) {
        ComPtr<IMMDevice> device;
        if (FAILED(all->GetDefaultAudioEndpoint(eCapture, role, &device))) continue;
        const auto driver = text(device.Get(), PKEY_DeviceInterface_FriendlyName);
        if (std::ranges::find(drivers, driver) == std::end(drivers)) return device;
    }
    // While someone watches this PC, their voice may have taken its place.
    ComPtr<IMMDevice> device;
    if (const auto before = noted(); !before.empty() && !before[1].empty() && SUCCEEDED(all->GetDevice(before[1].c_str(), &device))) {
        DWORD state = 0;
        if (SUCCEEDED(device->GetState(&state)) && state == DEVICE_STATE_ACTIVE) return device;
    }
    return nullptr;
}

void hear(IMMDevice &device, const std::atomic<bool> &wanted, const std::function<void(const std::string &)> &give) {
    const auto chosen = id(&device);
    if (chosen.empty() || chosen != id(microphone().Get())) return;
    const WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, rate, rate * 2, 2, 16, 0};
    const auto client = open(device, format, 0, 100);
    ComPtr<IAudioCaptureClient> source;
    check(client->GetService(IID_PPV_ARGS(&source)));
    check(client->Start());
    std::string heard;
    for (int round = 0; wanted; Sleep(5)) {
        if (++round % 10 == 0 && (selected(false) == L"off" || (round % 100 == 0 && id(microphone().Get()) != chosen))) return;
        for (UINT32 frames = 0;;) {
            check(source->GetNextPacketSize(&frames));
            if (!frames) break;
            BYTE *data;
            DWORD flags;
            check(source->GetBuffer(&data, &frames, &flags, nullptr, nullptr));
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) heard.append(frames * 2, '\0');
            else heard.append(reinterpret_cast<const char *>(data), frames * 2);
            check(source->ReleaseBuffer(frames));
        }
        for (; heard.size() >= piece * 2; heard.erase(0, piece * 2)) give(heard.substr(0, piece * 2));
    }
}

void Voice::add(const std::string &bytes) {
    std::vector<short> samples(bytes.size() / 2);
    std::memcpy(samples.data(), bytes.data(), samples.size() * 2);
    const std::lock_guard lock(mutex);
    for (const auto sample : samples) waiting.push_back(sample / 32768.0f);
    // The network held some back. Only the newest is still worth hearing.
    if (waiting.size() > 15 * piece) waiting.erase(waiting.begin(), waiting.end() - 4 * piece);
}

void Voice::take(float *to, size_t count, float strength) {
    const std::lock_guard lock(mutex);
    // A small store evens out what arrives a little early or late.
    if (!begun && waiting.size() >= 3 * piece) begun = true;
    const auto there = begun ? std::min(count, waiting.size()) : 0;
    std::ranges::transform(waiting.begin(), waiting.begin() + there, to, [strength](float sample) { return sample * strength; });
    std::fill(to + there, to + count, 0.0f);
    waiting.erase(waiting.begin(), waiting.begin() + there);
    if (there < count) begun = false;
}

void Voice::speak(const Cable &cable, const std::atomic<bool> &wanted) {
    (void)devices();
    const WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 1, rate, rate * 4, 4, 32, 0};
    const auto client = open(*cable.speaker.Get(), format, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 20);
    const std::unique_ptr<void, decltype(&CloseHandle)> due(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
    check(client->SetEventHandle(due.get()));
    ComPtr<IAudioRenderClient> target;
    check(client->GetService(IID_PPV_ARGS(&target)));
    UINT32 size;
    check(client->GetBufferSize(&size));
    {
        const std::lock_guard lock(mutex);
        waiting.clear();
        begun = false;
    }
    check(client->Start());
    float level = strength(cable);
    for (int round = 0; wanted; ++round) {
        WaitForSingleObject(due.get(), 200);
        if (round % 100 == 99) level = strength(cable);
        UINT32 used;
        check(client->GetCurrentPadding(&used));
        if (used == size) continue;
        BYTE *data;
        check(target->GetBuffer(size - used, &data));
        take(reinterpret_cast<float *>(data), size - used, level);
        check(target->ReleaseBuffer(size - used, 0));
    }
    client->Stop();
}
}
