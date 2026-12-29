#pragma once
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <string_view>

namespace chubby {
  // Check membership and the device's own signature against the parent history separately.
  class Management {
  public:
    static Management create(std::string_view mode, const std::set<std::string> &admins = {},
                             std::string_view password = {});
    static Management read(const nlohmann::json &data);
    const nlohmann::json &json() const { return rules; }
    bool allows(std::string_view author) const;
    std::string prove(std::string_view author, std::string_view payload, std::string_view password = {}) const;
    bool verify(std::string_view author, std::string_view payload, std::string_view proof) const;

  private:
    nlohmann::json rules = {{"mode","open"}, {"admins",nlohmann::json::array()}, {"publicKey",""}, {"lockedKey",""}};
    std::string message(std::string_view author, std::string_view payload) const;
  };
}
