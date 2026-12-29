#include "features.h"
#include "worker.h"
#include <algorithm>
#include <sstream>

namespace chubby {
  namespace fs = std::filesystem;

  void Features::add(const fs::path &file, std::set<std::string> says) {
    marks[file.stem().string()] = std::move(says);
    files.emplace(file.stem().string(), file);
  }

  bool Features::marked(const std::string &name, const char *mark) const {
    const auto found = marks.find(name);
    return found != marks.end() && found->second.contains(mark);
  }

  std::string Features::first(const char *mark) const {
    const auto found = std::ranges::find_if(marks, [mark](const auto &feature) { return feature.second.contains(mark); });
    return found == marks.end() ? std::string() : found->first;
  }

  static std::set<std::string> marks_of(const fs::path &file) {
    std::set<std::string> found;
    const auto module = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    for (const char *mark : {"COMPANION", "WATCHED", "EVERYONE", "RECEIVE", "INSTALLS", "SCREENS"})
      if (module && FindResourceA(module, mark, MAKEINTRESOURCEA(10))) found.insert(mark);
    if (module) FreeLibrary(module);
    return found;
  }

  const fs::path *Features::find(const std::string &name) const {
    const auto found = files.find(name);
    return found == files.end() ? nullptr : &found->second;
  }

  const fs::path *Features::engine(const std::string &name) const {
    const auto found = engines.find(name);
    return found == engines.end() ? nullptr : &found->second;
  }

  const fs::path *Features::program(const std::string &name) const {
    const auto file = find(name);
    return file && file->extension() == ".exe" ? file : nullptr;
  }

  std::vector<std::string> ask(const fs::path &program, const std::wstring &arguments, DWORD timeout) {
    Worker worker(program, arguments, Worker::Role::feature);
    std::vector<std::string> lines;
    for (const auto until = GetTickCount64() + timeout; GetTickCount64() < until; Sleep(10)) {
      const bool ended = !worker.running();
      for (std::string line; !(line = worker.receive()).empty();) lines.push_back(std::move(line));
      if (!ended) continue;
      require(worker.exit_code() == 0);
      return lines;
    }
    throw std::runtime_error("No answer");
  }

  Version read_version(const std::string &line) {
    std::istringstream words(line);
    Version version;
    char mark = 0;
    require(bool(words >> mark >> version.list >> version.features >> version.built) && mark == '=');
    return Version::read(version.json());
  }

  Features::Features(const fs::path &runtime) {
    std::error_code error;
    const auto folder = runtime / "features";
    // Which feature a file belongs to: its name, or the folder it is in.
    const auto owner = [](const fs::path &relative) { return std::next(relative.begin()) == relative.end() ? relative.stem().string() : relative.begin()->string(); };
    std::set<std::string> present;
    // Lock the files first, then check them.
    for (fs::recursive_directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error)) {
      const auto relative = entry->path().lexically_relative(folder);
      if (entry->is_directory(error)) {
        if (relative == fs::path("Host") / "config") entry.disable_recursion_pending();  // The host writes there.
        continue;
      }
      LocalHandle lock(CreateFileW(entry->path().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
      if (lock.get() == INVALID_HANDLE_VALUE) lock.release();
      else locks.push_back(std::move(lock));
      present.insert(owner(relative));
    }
    if (present.empty() && !fs::exists(runtime / "Runner.exe", error)) return;
    // Only this program knows our key and the list. It says which version this is, and then about each file of the features that were chosen.
    try {
      std::map<std::string, fs::path> main;
      std::set<std::string> bad;
      for (const auto &line : ask(runtime / "Runner.exe", L"--check-features", 30000)) {
        if (line.front() == '=') own = read_version(line);
        else if (line.front() == '~') all = std::stoul(line.substr(1));
        else {
          const auto file = fs::path(line.substr(1)).lexically_relative("features");
          const auto name = owner(file);
          names.insert(name);
          if (line.front() != '+') bad.insert(name);
          const auto parts = std::distance(file.begin(), file.end());
          // A program or library in the folder itself is the feature, unless there is one beside the folder. Everything else belongs to it.
          if (parts == 1) main[name] = file;
          else if (parts == 2 && (file.extension() == ".exe" || file.stem() == name)) main.try_emplace(name, file);
        }
      }
      for (const auto &name : names) {
        const auto file = main.find(name);
        if (bad.contains(name) || file == main.end()) unusable.push_back(name);
        else if (file->second.has_parent_path()) add_engine(name, folder / file->second);
        else add(folder / file->second, marks_of(folder / file->second));
      }
      return;
    } catch (const std::exception &) { /* As without an answer. */ }
    // Without a complete answer no feature is used. The base works on its own.
    files.clear();
    engines.clear();
    marks.clear();
    names.clear();
    own = {};
    unusable.assign(present.begin(), present.end());
  }
}
