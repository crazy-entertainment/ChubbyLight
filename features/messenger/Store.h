#pragma once
#include <nlohmann/json.hpp>
#include <filesystem>
#include <functional>

// The conversations of this user, one with each PC. Several of our programs use them at once: the launcher's requests, the delivery and
// what other PCs bring. {"<PC>":[{"id","mine","time","text" or "file","path","state","seen"}]}, the newest last.
// A message from here is "waiting" until the other PC has it, and then "sent", or "partly" if some files couldn't be read. It is "gone"
// if its file is no longer there, and "failed" if it never arrives. One from there is "received".
namespace store {
std::filesystem::path folder();
nlohmann::json read();
// Nobody else reads or writes meanwhile.
void change(const std::function<void(nlohmann::json &)> &edit);
nlohmann::json *find(nlohmann::json &all, const std::string &peer, const std::string &id);
}
