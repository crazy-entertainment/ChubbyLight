#include "Files.h"
#include <cstdio>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;
using nlohmann::json;
#define CHECK(test) do { if (!(test)) throw std::runtime_error("Failed: " #test); } while (0)

// What a hijacked PC could send while this one fetches "report" from it.
int main() try {
    const auto root = fs::temp_directory_path() / ("chubby-files-" + std::to_string(GetCurrentProcessId()));
    const auto folder = root / "home", outside = root / "outside";
    fs::create_directories(folder / "report");
    fs::create_directories(outside);
    std::error_code refused;  // Windows may not let a normal user make one. Then the name is simply free.
    fs::create_directory_symlink(outside, folder / "report" / "link", refused);
    const auto junction = "mklink /j \"" + (folder / "report" / "junction").string() + "\" \"" + outside.string() + "\" >nul";
    CHECK(!std::system(junction.c_str()));

    const auto name = L"FilesTest." + std::to_wstring(GetCurrentProcessId());
    auto theirs = chubby::LocalPipe::create(name, L"S-1-5-11");  // Every signed-in user. It is only a test.
    auto ours = chubby::LocalPipe::connect(name);
    CHECK(theirs && ours && theirs->accept(1000));
    json summary;
    std::jthread sender([&] {
        Talk talk(std::move(theirs));
        const auto file = [&](const std::string &path) {
            talk.say({{"path",path},{"size",4},{"time",uint64_t(133'000'000'000'000'000)}});
            talk.give("evil");
        };
        for (const auto path : {"evil.bat", "reports", "report/../evil.bat", "../report", "report/..", "C:/evil.bat", "report\\..\\evil.bat", "/report", "report//x",
                                "report/a:stream", "report/con", "report/x. ", "report/gpj.\xE2\x80\xAE" "exe", "report/junction/evil.bat", ""}) file(path);
        if (!refused) file("report/link/evil.bat");
        talk.say({{"path","other"}});
        file("report/good.txt");
        talk.say({{"end",true}});
        summary = talk.hear();
    });
    Talk talk(std::move(ours));
    const auto previous = fs::current_path();
    fs::current_path(root);
    const auto unrelated = root / ".4-133000000000000000.chubbypart";
    std::ofstream(unrelated) << "keep";
    const auto result = files::receive(talk, folder, "report");
    fs::current_path(previous);
    CHECK(fs::file_size(unrelated) == 4);
    fs::remove(unrelated);
    sender.join();
    CHECK(result == summary && result.at("files") == 1 && result.at("skipped").size() == (refused ? 16 : 17));
    size_t found = 0;
    for (const auto &item : fs::recursive_directory_iterator(root)) if (item.is_regular_file()) ++found;
    CHECK(found == 1 && fs::file_size(folder / "report" / "good.txt") == 4 && fs::is_empty(outside));
    CHECK(files::name("C:/a/report") == "report" && files::name("C:/a/report\\") == "report" && files::name("C:/").empty());
    fs::remove_all(root);
    std::puts("PASS only what was asked for arrives, and only inside the folder");
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
