#pragma once
#include <windows.h>
#include <string>

// UTF-8 is what PCs and agents speak, UTF-16 what Windows wants. Broken characters are replaced and never stop anything.
inline std::wstring wide(const std::string &text) {
    std::wstring result(size_t(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), result.data(), int(result.size()));
    return result;
}

inline std::string narrow(const std::wstring &text) {
    std::string result(size_t(WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), result.data(), int(result.size()), nullptr, nullptr);
    return result;
}
