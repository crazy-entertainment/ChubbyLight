#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace {
constexpr DWORD rate = 16000;
constexpr size_t block = rate / 20; // one meter sample every 50 ms
using Samples = std::array<short, block>;

struct Input {
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HWAVEIN mic{};
    Samples buffers[6]{};
    WAVEHDR headers[6]{};

    bool start() {
        WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, rate, rate * 2, 2, 16, 0};
        if (!ready || waveInOpen(&mic, WAVE_MAPPER, &format, reinterpret_cast<DWORD_PTR>(ready), 0, CALLBACK_EVENT)) return false;
        for (size_t i = 0; i < std::size(headers); ++i) {
            auto &header = headers[i];
            header.lpData = reinterpret_cast<char *>(buffers[i].data());
            header.dwBufferLength = sizeof(Samples);
            if (waveInPrepareHeader(mic, &header, sizeof(header)) || waveInAddBuffer(mic, &header, sizeof(header))) return false;
        }
        return waveInStart(mic) == MMSYSERR_NOERROR;
    }
    ~Input() {
        if (mic) {
            waveInReset(mic);
            for (auto &header : headers) if (header.dwFlags & WHDR_PREPARED) waveInUnprepareHeader(mic, &header, sizeof(header));
            waveInClose(mic);
        }
        if (ready) CloseHandle(ready);
    }
};

// Only an explicit Send from the still-open composer commits audio to disk.
bool submitted(HANDLE pipe, std::vector<short> &audio) {
    Input in;
    if (!in.start()) return false;
    size_t i = 0;
    auto last = GetTickCount64();
    for (;;) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) return false;
        if (available >= 5) {
            char command[5];
            DWORD read = 0;
            return ReadFile(pipe, command, 5, &read, nullptr) && read == 5 && !memcmp(command, "send\n", 5) && audio.size() >= rate / 2;
        }
        if (GetTickCount64() - last > 3000) return false;
        auto &header = in.headers[i];
        if (!(header.dwFlags & WHDR_DONE)) {
            WaitForSingleObject(in.ready, 50);
            continue;
        }
        if (header.dwBytesRecorded != sizeof(Samples)) return false;
        const auto &samples = in.buffers[i];
        audio.insert(audio.end(), samples.begin(), samples.end());
        int peak = 0;
        for (short sample : samples) peak = std::max(peak, std::abs(int(sample)));
        if (waveInAddBuffer(in.mic, &header, sizeof(header))) return false;
        i = (i + 1) % std::size(in.headers);
        last = GetTickCount64();
        std::cout << "{\"ms\":" << audio.size() * 1000 / rate << ",\"peak\":" << peak << "}" << std::endl;
        if (audio.size() >= rate * 900) return true;
    }
}
}

// 16-bit mono WAV stays playable on every peer, including PCs without an AAC encoder.
bool record_voice(const std::filesystem::path &path) {
    std::vector<short> audio;
    const auto pipe = GetStdHandle(STD_INPUT_HANDLE);
    if (GetFileType(pipe) != FILE_TYPE_PIPE || !submitted(pipe, audio)) return false;
    // The input handle is closed at the limit. Keep the draft until Send or Cancel.
    if (audio.size() >= rate * 900) {
        std::string command;
        if (!std::getline(std::cin, command) || command != "send") return false;
    }
    const DWORD bytes = DWORD(audio.size() * 2);
    const DWORD riff = 36 + bytes;
    const PCMWAVEFORMAT format{{WAVE_FORMAT_PCM, 1, rate, rate * 2, 2}, 16};
    static_assert(sizeof(format) == 16);
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.write("RIFF", 4).write(reinterpret_cast<const char *>(&riff), 4).write("WAVEfmt \x10\0\0\0", 12);
    file.write(reinterpret_cast<const char *>(&format), 16).write("data", 4).write(reinterpret_cast<const char *>(&bytes), 4);
    file.write(reinterpret_cast<const char *>(audio.data()), bytes);
    file.close();
    return true;
}
