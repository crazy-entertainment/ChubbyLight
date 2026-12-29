#pragma once
#include "household.h"
#include "windows_service.h"
#include <map>
#include <set>

namespace chubby {
  // What a program of ours has to say until it ends, line by line. Throws if it fails or takes longer than that.
  std::vector<std::string> ask(const std::filesystem::path &program, const std::wstring &arguments, DWORD timeout);

  // How Runner.exe names a version: "=", the hash of its list, the selection and when it was built.
  Version read_version(const std::string &line);

  // The optional features of this installation. Each is a file in the folder "features", a folder there with its name, or both. Setup put in what was
  // chosen. All of it is checked once against our signed list. From then on nobody can change it until we end, so using it costs nothing extra. A
  // feature with a file that doesn't match stays unused.
  class Features {
  public:
    Features() = default;
    explicit Features(const std::filesystem::path &runtime);
    // The marks are what the file says about itself, each with a resource of that name:
    // COMPANION: its program accompanies streams, on both PCs. WATCHED: it shows the user of this PC who is watching.
    // EVERYONE: every PC of the Hive may use it until the user of this PC takes that away.
    // RECEIVE: the guest accepts a local two-bit receive mask at startup.
    // INSTALLS: it may hand the service a new version of ChubbyLight.
    // SCREENS: it may create displays on behalf of the service.
    void add(const std::filesystem::path &file, std::set<std::string> marks = {});
    // Host and Viewer are programs of others in a folder of their own, and have nothing to say about themselves.
    void add_engine(const std::string &name, const std::filesystem::path &file) { engines[name] = file; }

    // The file of a usable feature, such as "Remote". Null if this PC doesn't have it.
    const std::filesystem::path *find(const std::string &name) const;
    // The same, but only for a feature that runs on its own.
    const std::filesystem::path *program(const std::string &name) const;
    bool accompanies(const std::string &name) const { return marked(name, "COMPANION"); }
    bool shows_watchers(const std::string &name) const { return marked(name, "WATCHED"); }
    bool shows_watchers() const { return !first("WATCHED").empty(); }
    bool for_everyone(const std::string &name) const { return marked(name, "EVERYONE"); }
    bool filters_inbox(const std::string &name) const { return marked(name, "RECEIVE"); }
    // The program of "Host" or the library of "Viewer". Null if this PC doesn't have it.
    const std::filesystem::path *engine(const std::string &name) const;
    // What was chosen for this PC, also if it is damaged. Nothing if that can't be said.
    const std::set<std::string> &chosen() const { return names; }
    // The feature that installs versions, or nothing.
    std::string installer() const { return first("INSTALLS"); }
    std::string screen_maker() const { return first("SCREENS"); }
    const std::map<std::string, std::filesystem::path> &usable() const { return files; }
    const std::vector<std::string> &damaged() const { return unusable; }
    // Which version of ChubbyLight this is. Its list is empty for a build that nobody packed.
    const Version &version() const { return own; }
    // The bits of everything that this version has to offer.
    unsigned offered() const { return all; }

  private:
    bool marked(const std::string &name, const char *mark) const;
    std::string first(const char *mark) const;
    std::map<std::string, std::filesystem::path> files, engines;
    std::set<std::string> names;
    std::map<std::string, std::set<std::string>> marks;
    std::vector<std::string> unusable;
    Version own;
    unsigned all = 0;
    std::vector<LocalHandle> locks;
  };
}
