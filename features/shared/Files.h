#pragma once
#include "Talk.h"
#include "Text.h"
#include <filesystem>
#include <functional>

// Copies a file or a folder of any size to another PC. If the copy breaks off, the next one with the same source and
// destination continues where it stopped. A file only gets its name once it is complete.
namespace files {
    // The name under which a copy arrives. Someone may have written the folder with a slash at the end.
    std::string name(const std::filesystem::path &source);
    // Creates the folder that receives it, if it isn't there, and gives its full path.
    std::filesystem::path folderFor(const std::filesystem::path &folder);

    // Everything that belongs to a file or folder, folders before what is in them. Names use slashes and begin with the name of
    // the source. What can't be copied has a problem.
    struct Found {
        std::filesystem::path path;
        std::string name, problem;
        bool folder = false;
    };
    void walk(const std::filesystem::path &source, const std::function<void(const Found &)> &visit);
    // Whether Windows can use a name from another PC, and it can't lead out of the folder it goes to.
    bool usable(const std::string &name);
    std::string windowsError();

    // One PC sends, the other one receives into a folder, where the source keeps its name. Both get the same summary:
    // how many files and bytes arrived, and what was left out and why.
    nlohmann::json send(Talk &talk, const std::filesystem::path &source,
                        const std::function<void(uint64_t)> &advanced = {});
    // The receiver knows the name, and takes nothing else. It stops if all files together are larger than the limit. With "spare" the
    // folder is there for this alone: that much of the drive stays free, and nothing else stays there, such as what an earlier try left.
    nlohmann::json receive(Talk &talk, const std::filesystem::path &folder, const std::string &name, uint64_t limit = UINT64_MAX, uint64_t spare = 0);
    // Whether this many bytes fit on that drive and leave as much as "spare".
    bool fits(const std::filesystem::path &folder, uint64_t size, uint64_t spare);
}
