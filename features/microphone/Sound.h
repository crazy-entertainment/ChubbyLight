#pragma once
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

// Sound on this PC: the user's microphone, and the one that other programs hear a voice from.
namespace sound {
using Microsoft::WRL::ComPtr;
constexpr int rate = 48000, piece = rate / 100;  // One channel with 16 bits, in pieces of 10 ms.

struct Problem : std::runtime_error {
    explicit Problem(HRESULT result) : std::runtime_error("Windows refused the sound"), code(result) {}
    HRESULT code;
};

// A driver whose speaker side comes out as a microphone. Whoever sends sound into it speaks to every program that listens there.
struct Cable {
    ComPtr<IMMDevice> speaker, microphone;
    std::wstring name() const;  // As programs list the microphone.
};
// The one from Steam, or VB-CABLE. Without a speaker there is none on this PC.
Cable cable();
struct Endpoint { std::wstring key, name; };
std::vector<Endpoint> endpoints(bool virtualInput);
std::wstring selected(bool virtualInput);
bool selectInput(bool virtualInput, const std::wstring &key);
// Steam passes PCM between endpoints without converting it. Only setup may change the format.
bool matchingFormats(const Cable &cable, bool repair = false);
// Whether another program is recording from this microphone right now.
bool listening(IMMDevice &microphone);

// Makes the cable the microphone that Windows uses by itself. False if it is already, if another of our programs has done it, or while
// a program records from the user's own one. That may just be a call that nobody speaks in any more, so not if this PC is "deserted". What was chosen before is written down, so that put_back() also works after a crash, at the latest when the user signs in.
bool choose(const Cable &cable, bool deserted);
// Unless the user has chosen something else in the meantime, or the program that made the choice still runs.
void put_back();

// A new device can become the one that Windows uses by itself. Afterwards everything is as the user had chosen it.
void keep_choice(const std::function<void()> &change);

// The user's own, as chosen in Windows. Null if this PC has none.
ComPtr<IMMDevice> microphone();
// Hands over what it hears, piece by piece, until "wanted" is false or the user has chosen another one.
void hear(IMMDevice &microphone, const std::atomic<bool> &wanted, const std::function<void(const std::string &)> &give);

// Speaks into the cable. What arrives too late or all at once is left out, so the voice never lags behind.
class Voice {
public:
    void add(const std::string &bytes);
    // Until "wanted" is false.
    void speak(const Cable &cable, const std::atomic<bool> &wanted);

private:
    std::mutex mutex;
    std::vector<float> waiting;
    bool begun = false;
    void take(float *to, size_t count, float strength);
};
}
