#pragma once
#include <nlohmann/json.hpp>
#include <windows.h>
#include <filesystem>
#include <functional>
#include <optional>

// What was copied on this PC. All of this belongs to the thread that called start().
namespace clipboard {
    enum class Mode : DWORD { everything, pictures, text };
    Mode mode();
    bool setMode(Mode choice);
    // Marks a copy with its ID, also for other programs of ours.
    UINT mark();

    struct Copy {
        // Which PC it came from first, and which copy it is. It stays the same on every PC it goes to.
        std::string id;
        nlohmann::json formats = nlohmann::json::array();  // Name and size of each, in the order of the data.
        std::string data;
        std::vector<std::filesystem::path> files;
        // Files that don't lie in a folder here: in a mail, a ZIP file, or on a third PC that this one watches.
        bool handed = false;
        bool any() const { return handed || !files.empty(); }
    };

    // Tells whenever something else is in the clipboard and it wasn't us.
    void start(std::function<void()> changed);
    // The ID of this PC.
    void belongs_to(const std::string &pc);
    // Empty if there is nothing that could go to another PC. Throws while another program keeps the clipboard.
    std::optional<Copy> take();
    bool put(const std::string &id, const nlohmann::json &formats, const std::string &data);
    // Whether nothing at all is in there. Password managers clear it after a while.
    bool empty();
    // Clears it if it still holds this copy.
    void clear(const std::string &id);
}
