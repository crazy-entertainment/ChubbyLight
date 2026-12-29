#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <nlohmann/json.hpp>
#include <array>
#include <filesystem>

using Microsoft::WRL::ComPtr;
using nlohmann::json;

namespace {
// Read local samples without an audio device. Keep only the loudest sample per interval.
json peaks(IMFSourceReader *reader) {
    constexpr DWORD track = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    PROPVARIANT duration{};
    if (FAILED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &duration))) return nullptr;
    const auto length = duration.vt == VT_UI8 ? duration.uhVal.QuadPart : 0;
    PropVariantClear(&duration);
    if (!length || length > 24ULL * 3600 * 10000000) return nullptr;
    json result = {{"duration", length / 10000}};
    if (length > 900ULL * 10000000) return result;
    ComPtr<IMFMediaType> format, decoded;
    UINT32 rate = 0, channels = 0, bits = 0;
    if (FAILED(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE)) ||
        FAILED(reader->SetStreamSelection(track, TRUE)) ||
        FAILED(MFCreateMediaType(&format)) ||
        FAILED(format->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
        FAILED(format->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM)) ||
        FAILED(format->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16)) ||
        FAILED(reader->SetCurrentMediaType(track, nullptr, format.Get())) ||
        FAILED(reader->GetCurrentMediaType(track, &decoded)) ||
        FAILED(decoded->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) || !rate || rate > 192000 ||
        FAILED(decoded->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) || !channels || channels > 8 ||
        FAILED(decoded->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) || bits != 16) return result;
    std::array<int, 96> bars{};
    const auto start = GetTickCount64();
    for (int block = 0; block < 100000 && GetTickCount64() - start < 7000; ++block) {
        DWORD flags = 0;
        LONGLONG at = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(track, 0, nullptr, &flags, &at, &sample)) ||
            (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))) break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            result["peaks"] = bars;
            break;
        }
        if (!sample || at < 0 || uint64_t(at) >= length) continue;
        ComPtr<IMFMediaBuffer> data;
        BYTE *raw = nullptr;
        DWORD size = 0;
        if (FAILED(sample->ConvertToContiguousBuffer(&data)) || FAILED(data->Lock(&raw, nullptr, &size))) break;
        const auto pcm = reinterpret_cast<const short *>(raw);
        for (DWORD i = 0; i < size / 2; ++i) {
            const auto time = uint64_t(at) + uint64_t(i / channels) * 10000000 / rate;
            const auto bin = time * bars.size() / length;
            if (bin >= bars.size()) break;
            bars[bin] = std::max(bars[bin], std::abs(int(pcm[i])));
        }
        data->Unlock();
    }
    return result;
}
}

json waveform(const std::filesystem::path &path) {
    // Messenger also runs on Windows editions with no media components.
    if (!LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) ||
        !LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) ||
        FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return nullptr;
    json result;
    {
        ComPtr<IStream> input;
        ComPtr<IMFByteStream> bytes;
        ComPtr<IMFSourceReader> reader;
        if (SUCCEEDED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &input)) &&
            SUCCEEDED(MFCreateMFByteStreamOnStream(input.Get(), &bytes)) &&
            SUCCEEDED(MFCreateSourceReaderFromByteStream(bytes.Get(), nullptr, &reader))) result = peaks(reader.Get());
    }
    MFShutdown();
    return result;
}
