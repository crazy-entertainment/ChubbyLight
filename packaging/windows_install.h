#pragma once
#include <windows.h>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

// Install for the whole PC, as Sunshine does: one folder in Program Files that only administrators can change, a
// Windows service that runs from it, firewall rules for the local network and an entry in Windows' app list.
// The name is the folder, the service and the user's data folder. Tests use another one.
bool elevated();
std::filesystem::path programFolder(const std::wstring &name);
// Asks Windows for permission. 2 means the user declined.
int runElevated(const std::filesystem::path &program, const std::wstring &arguments);
// The ID of the Windows user who runs this. An administrator who only gives permission is somebody else.
std::wstring currentUser();
// The new version doesn't start on this PC, and the one before runs again.
struct PutBack : std::runtime_error { using runtime_error::runtime_error; };
// What package.cpp knows about the version that gets installed.
struct NewVersion {
    std::function<void(const std::filesystem::path &)> unpack;  // Into a new folder.
    std::function<bool(const std::filesystem::path &)> same;    // Whether the version in this folder only differs in its features.
    std::function<void(const std::filesystem::path &)> trim;    // Takes the features that weren't chosen out of the version in this folder.
};
// Ends the launcher and all streams first. A PC that was part of a Hive before now belongs to this Windows user, unless it already belongs to one.
void installWindows(const std::wstring &name, const std::wstring &selection, const std::wstring &user, const NewVersion &version);
// Needs administrator rights and the installed Runner.exe as self.
void uninstallWindows(const std::wstring &name, const std::filesystem::path &self);
void removeUserEntries(const std::wstring &name);

// What a feature would still put back for this user at the next sign-in, such as their own microphone. By then its program would be gone. So a copy
// from before the removal does it right after.
class LastOrders {
public:
    explicit LastOrders(const std::filesystem::path &current);
    ~LastOrders();
    void carryOut() const;
private:
    struct Order { std::wstring name, arguments; std::filesystem::path program; };
    std::vector<Order> orders;
};
