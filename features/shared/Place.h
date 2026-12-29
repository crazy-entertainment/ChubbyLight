#pragma once
#include <windows.h>
#include <shlobj.h>
#include <filesystem>
#include <stdexcept>

// This program: Program Files\ChubbyLight\current\features\….exe
inline std::filesystem::path this_program() {
    wchar_t path[32768];
    GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
    return path;
}

// Where Windows keeps something. The user may have moved it.
inline std::filesystem::path place(REFKNOWNFOLDERID folder) {
    PWSTR path = nullptr;
    const bool there = SUCCEEDED(SHGetKnownFolderPath(folder, 0, nullptr, &path));
    const std::filesystem::path found = there ? path : L"";
    CoTaskMemFree(path);
    if (!there) throw std::runtime_error("Windows doesn't say where a folder is");
    return found;
}
