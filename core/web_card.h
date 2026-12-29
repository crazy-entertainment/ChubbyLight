#pragma once
#include <nlohmann/json.hpp>
#include <string_view>

namespace web {
bool public_address(const unsigned char *ipv4);
bool eligible(std::string_view url);
nlohmann::json card(std::string_view url, std::string_view html);
}
