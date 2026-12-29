#include "Store.h"
#include "Place.h"
#include "local_pipe.h"
#include <algorithm>
#include <fstream>
#include <set>

namespace store {
namespace fs = std::filesystem;
using nlohmann::json;

fs::path folder() {
    static const auto found = [] {
        // Only a test says where.
        if (const auto tested = _wgetenv(L"CHUBBY_MESSAGES")) return fs::path(tested);
        return place(FOLDERID_LocalAppData) / "ChubbyLight" / "Messages";
    }();
    fs::create_directories(found);
    return found;
}

static json load() {
    const auto file = folder() / "messages.json";
    if (!fs::exists(file)) return json::object();
    json all;
    {
        std::ifstream in(file, std::ios::binary);
        if (!in) throw std::runtime_error("The messages can't be read");
        all = json::parse(in, nullptr, false);
    }
    if (all.is_object()) return all;
    // Nobody can read this any more, but it isn't thrown away either.
    fs::rename(file, folder() / "messages.broken");
    return json::object();
}

// One at a time, also between programs.
struct Turn {
    chubby::LocalHandle lock;
    Turn() : lock(CreateMutexW(nullptr, FALSE, (L"Local\\ChubbyLight.Messages." + std::to_wstring(fs::hash_value(folder()))).c_str())) {
        if (!lock || WaitForSingleObject(lock.get(), 10000) == WAIT_TIMEOUT) throw std::runtime_error("The messages are in use");
    }
    ~Turn() { ReleaseMutex(lock.get()); }
};

json read() {
    const Turn turn;
    return load();
}

void change(const std::function<void(json &)> &edit) {
    const Turn turn;
    auto all = load();
    std::set<std::string> recordings;
    for (const auto &messages : all) for (const auto &message : messages)
        if (message.contains("recording")) recordings.insert(message.at("recording").get<std::string>());
    edit(all);
    // Keep pending sends and receipts until acknowledged, in addition to the last 200.
    const auto done = [](const json &message) { return message.at("state") != "waiting" && !message.value("pendingRead", false); };
    for (auto &messages : all) {
        auto spare = std::ranges::count_if(messages, done) - 200;
        std::erase_if(messages.get_ref<json::array_t &>(), [&](const json &message) { return done(message) && spare-- > 0; });
    }
    for (const auto &messages : all) for (const auto &message : messages)
        if (message.contains("recording")) recordings.erase(message.at("recording").get<std::string>());
    // Never half a file, whatever happens.
    const auto next = folder() / "messages.new";
    {
        std::ofstream out(next, std::ios::binary);
        out << all.dump(-1, ' ', false, json::error_handler_t::replace);
        if (!out.flush()) throw std::runtime_error("The disk is full");
    }
    if (!MoveFileExW(next.c_str(), (folder() / "messages.json").c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) throw std::runtime_error("The messages can't be saved");
    // Prune only app-created recordings, after the history change is durable.
    for (const auto &id : recordings) {
        if (id.size() != 36 || id.find_first_not_of("0123456789ABCDEF-") != id.npos) continue;
        const auto root = folder() / "Voice notes", dir = root / id;
        if ((GetFileAttributesW(root.c_str()) | GetFileAttributesW(dir.c_str())) & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        std::error_code error;
        fs::remove(dir / "Voice note.wav", error);
        fs::remove(dir, error);
    }
}

json *find(json &all, const std::string &peer, const std::string &id) {
    const auto messages = all.find(peer);
    if (messages != all.end()) for (auto &message : *messages) if (message.at("id") == id) return &message;
    return nullptr;
}
}
