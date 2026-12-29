#pragma once
#include "identity.h"
#include <charconv>
#include <filesystem>

namespace chubby {
  inline unsigned number(const wchar_t *text, unsigned maximum) {
    auto bytes = std::filesystem::path(text).string();
    unsigned value = 0;
    auto end = bytes.data() + bytes.size();
    auto parsed = std::from_chars(bytes.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end && value <= maximum);
    return value;
  }
}
