#pragma once
#include <nlohmann/json.hpp>

// What an agent sees and does on this PC's screen, with the rights of the signed-in user. Positions are pixels of the
// picture that "look" gives of a whole screen.
namespace screen {
    nlohmann::json look(const nlohmann::json &request);
    // What the actions are, in words for the person at this PC. What gets typed can be a password, so it isn't in there.
    std::string describe(const nlohmann::json &request);
    void control(const nlohmann::json &request);
    // As if the user had opened it by double-click, so it stays when the agent leaves.
    void open(const std::wstring &target, const std::wstring &arguments);
}
