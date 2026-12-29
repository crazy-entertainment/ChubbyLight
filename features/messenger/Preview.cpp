#include <winsock2.h>
#include <ws2tcpip.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "web_card.h"
#include "Store.h"
#include "Text.h"
#include <memory>

namespace {
using namespace std;
using Internet = unique_ptr<void, decltype(&WinHttpCloseHandle)>;

// Pin one public address without changing the certificate name. No redirects, auth or cookies.
string fetch(const string &url, bool image) {
    if (!web::eligible(url)) return {};
    const auto end = url.find_first_of("/?#", 8);
    const auto host = wide(url.substr(8, end-8));
    auto path = end == string::npos ? wstring{} : wide(url.substr(end, url.find('#', end)-end));
    if (path.empty() || path.front() != '/') path.insert(0, 1, '/');
    ADDRINFOW hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (GetAddrInfoW(host.c_str(), nullptr, &hints, &found)) return {};
    unique_ptr<ADDRINFOW, decltype(&FreeAddrInfoW)> addresses(found, FreeAddrInfoW);
    wchar_t ip[INET_ADDRSTRLEN]{};
    for (auto entry = found; entry; entry = entry->ai_next) {
        auto &addr = reinterpret_cast<sockaddr_in *>(entry->ai_addr)->sin_addr;
        if (!web::public_address(reinterpret_cast<unsigned char *>(&addr))) return {};
        if (!*ip && !InetNtopW(AF_INET, &addr, ip, size(ip))) return {};
    }
    Internet session(WinHttpOpen(L"ChubbyLight/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!*ip || !session || !WinHttpSetTimeouts(session.get(), 3000, 3500, 3500, 3500)) return {};
    Internet site(WinHttpConnect(session.get(), host.c_str(), 443, 0), WinHttpCloseHandle);
    if (!site) return {};
    Internet request(WinHttpOpenRequest(site.get(), L"GET", path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    auto r = request.get();
    DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!r || !WinHttpSetOption(r, WINHTTP_OPTION_RESOLUTION_HOSTNAME, ip, DWORD(wcslen(ip)*sizeof(wchar_t))) ||
        !WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off)) ||
        !WinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(r, nullptr)) return {};
    DWORD status = 0, length = sizeof(status);
    wchar_t type[128]{};
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &length, nullptr) ||
        status != 200) return {};
    length = sizeof(type);
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_TYPE, nullptr, type, &length, nullptr)) return {};
    type[wcscspn(type, L"; ")] = 0;
    if (image ? (_wcsicmp(type, L"image/jpeg") && _wcsicmp(type, L"image/png")) : _wcsicmp(type, L"text/html")) return {};
    const DWORD limit = image ? 1024*1024 : 192*1024;
    string body(limit+1, '\0');
    DWORD used = 0;
    while (used <= limit) {
        DWORD count = 0;
        if (!WinHttpReadData(r, body.data()+used, limit+1-used, &count)) return {};
        if (!count) break;
        used += count;
    }
    return image && used > limit ? string{} : body.substr(0, min(used, limit));
}

string picture(const string &url) {
    auto data = fetch(url, true);
    if (data.empty()) return {};
    const bool png = data.starts_with("\x89PNG\r\n\x1a\n");
    if (!png && !data.starts_with("\xff\xd8\xff")) return {};
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> input;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&input)) ||
        FAILED(input->InitializeFromMemory(reinterpret_cast<BYTE *>(data.data()), DWORD(data.size()))) ||
        FAILED(factory->CreateDecoder(png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg, nullptr, &decoder)) ||
        FAILED(decoder->Initialize(input.Get(), WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        width < 48 || height < 48 || width > 4096 || height > 4096 || uint64_t(width)*height > 8000000) return {};
    DWORD length = DWORD(4*((data.size()+2)/3)+1);
    string encoded(length, '\0');
    if (!CryptBinaryToStringA(reinterpret_cast<BYTE *>(data.data()), DWORD(data.size()),
        CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded.data(), &length)) return {};
    return (png ? "data:image/png;base64," : "data:image/jpeg;base64,") + encoded.substr(0, length);
}
}

// Only read image headers, once per locally saved album item. Unknown codecs get a square tile.
float photo_ratio(const std::filesystem::path &path) {
    using Microsoft::WRL::ComPtr;
    // Incoming files run on a fresh guest thread. WIC needs COM on that thread as well.
    const auto started = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(started)) return 1.f;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || !height || !width) return 1.f;
    ComPtr<IWICMetadataQueryReader> tags;
    PROPVARIANT orientation{};
    if (SUCCEEDED(frame->GetMetadataQueryReader(&tags)) &&
        SUCCEEDED(tags->GetMetadataByName(L"/app1/ifd/{ushort=274}", &orientation)) &&
        orientation.vt == VT_UI2 && orientation.uiVal >= 5 && orientation.uiVal <= 8) std::swap(width, height);
    PropVariantClear(&orientation);
    return float(width) / float(height);
}

// Use the local message and character range so the URL stays out of the process command line.
nlohmann::json preview(const nlohmann::json &wish) {
    auto all = store::read();
    const auto message = store::find(all, wish.at("to"), wish.at("web"));
    if (!message || !message->contains("text")) return nullptr;
    const auto text = wide(message->at("text"));
    const auto url = narrow(text.substr(wish.at("start"), wish.at("length")));
    WSADATA sockets{};
    if (WSAStartup(MAKEWORD(2,2), &sockets)) return nullptr;
    auto card = web::card(url, fetch(url, false));
    if (!card.is_null()) {
        const auto image = picture(card.at("image"));
        if (card.at("title") == "" && card.at("description") == "" && image.empty()) return nullptr;
        card["image"] = image;
    }
    return card;
}
