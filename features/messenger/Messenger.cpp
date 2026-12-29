// The feature "Messenger": short messages and files for another PC of the Hive. The launcher runs this program for what the user does on
// its page, and the service runs it as a guest for each PC that brings something. A message waits here until the other PC has it.
#include "Door.h"
#include "Files.h"
#include "Guests.h"
#include "Store.h"
#include "album.h"
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <wincrypt.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <thread>

using nlohmann::json;
namespace fs = std::filesystem;

float photo_ratio(const fs::path &path);
json waveform(const fs::path &path);
bool record_voice(const fs::path &path);

namespace {
    constexpr size_t longest = 4000;  // Characters of a message, in bytes.
    constexpr size_t receipt_batch = 64;

    int64_t now() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    std::string new_id() {
        GUID id;
        wchar_t text[40];
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, text, 40)) throw std::runtime_error("Windows gave no number");
        return narrow(std::wstring(text + 1, 36));
    }

    bool good_id(const std::string &id) {
        return id.size() == 36 && id.find_first_not_of("0123456789ABCDEF-") == id.npos;
    }

    std::vector<std::string> receipt_ids(const json &words, const char *key, size_t limit = receipt_batch) {
        const auto list = words.find(key);
        if (list == words.end()) return {};
        if (!list->is_array() || list->size() > limit) throw std::runtime_error("Invalid read receipts");
        auto ids = list->get<std::vector<std::string>>();
        if (!std::ranges::all_of(ids, good_id)) throw std::runtime_error("Invalid read receipt ID");
        return ids;
    }

    auto pending_reads(const std::string &peer, const char *way) {
        std::vector<std::string> ids;
        const auto all = store::read();
        if (const auto messages = all.find(peer); messages != all.end()) for (const auto &message : *messages) {
            if (message.value("pendingRead", false) && message.value("receipts", "") == std::string_view(way)) {
                ids.push_back(message.at("id").get<std::string>());
                if (ids.size() == receipt_batch) break;
            }
        }
        return ids;
    }

    void acknowledge_reads(const std::string &peer, const std::vector<std::string> &ids, const char *way) {
        if (ids.empty()) return;
        store::change([&](json &all) {
            for (const auto &id : ids) if (const auto message = store::find(all, peer, id);
                message && message->value("receipts", "") == std::string_view(way)) message->erase("pendingRead");
        });
    }

    bool record_reads(const std::string &peer, const std::vector<std::string> &ids) {
        if (ids.empty()) return false;
        bool changed = false;
        store::change([&](json &all) {
            for (const auto &id : ids) if (const auto message = store::find(all, peer, id);
                message && message->at("mine") == true && !message->value("read", false)) {
                (*message)["read"] = true;
                changed = true;
            }
        });
        return changed;
    }

    // --- The page of the launcher

    bool local_file(const fs::path &path) {
        return path.is_absolute() && GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED &&
            !(GetFileAttributesW(path.c_str()) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE));
    }

    // Only on request, in this short-lived process. Ask Windows for a poster without opening the file in a player.
    std::string poster(const fs::path &path) {
        Microsoft::WRL::ComPtr<IShellItemImageFactory> item;
        HBITMAP image = nullptr;
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
            FAILED(item->GetImage({320,200}, SIIGBF_THUMBNAILONLY, &image))) return {};
        std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)> bitmap(image, DeleteObject);
        BITMAP shape{};
        if (!GetObjectW(image, sizeof(shape), &shape) || shape.bmWidth < 1 || shape.bmWidth > 320 ||
            shape.bmHeight < 1 || shape.bmHeight > 200) return {};
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), shape.bmWidth, shape.bmHeight, 1, 32, BI_RGB};
        constexpr DWORD start = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        BITMAPFILEHEADER header{0x4d42, start + DWORD(shape.bmWidth * shape.bmHeight * 4), 0, 0, start};
        std::vector<BYTE> bytes(header.bfSize);
        const auto dc = CreateCompatibleDC(nullptr);
        if (!dc) return {};
        const auto rows = GetDIBits(dc, image, 0, shape.bmHeight, bytes.data() + start, &info, DIB_RGB_COLORS);
        DeleteDC(dc);
        if (rows != shape.bmHeight) return {};
        memcpy(bytes.data(), &header, sizeof(header));
        memcpy(bytes.data() + sizeof(header), &info.bmiHeader, sizeof(info.bmiHeader));
        DWORD size = 4 * ((header.bfSize + 2) / 3) + 1;
        std::string encoded(size, '\0');
        if (!CryptBinaryToStringA(bytes.data(), header.bfSize, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded.data(), &size)) return {};
        encoded.resize(size);
        return "data:image/bmp;base64," + encoded;
    }

    void write(const std::string &peer, json message) {
        message.update({{"id",new_id()},{"mine",true},{"time",now()},{"state","waiting"}});
        store::change([&](json &all) { all[peer].push_back(message); });
    }

    void tag_photo(json &message, const fs::path &path, const std::string &batch) {
        if (!good_id(batch) || message.contains("folder") || !PathMatchSpecW(path.c_str(), L"*.jpg;*.jpeg;*.png;*.webp")) return;
        message["batch"] = batch;
        message["ratio"] = local_file(path) ? photo_ratio(path) : 1.f;
    }

    void write_file(const std::string &peer, const fs::path &path, const std::string &batch) {
        std::error_code error;
        // A whole drive has no name.
        if (!fs::exists(path, error) || files::name(path).empty()) return;
        json message = {{"file",files::name(path)},{"path",narrow(fs::absolute(path).wstring())}};
        if (fs::is_directory(path, error)) message["folder"] = true;
        else {
            const auto bytes = fs::file_size(path, error);
            if (!error) message["bytes"] = bytes;
        }
        tag_photo(message, path, batch);
        write(peer, std::move(message));
    }

    void pick(const std::string &peer) {
        using Microsoft::WRL::ComPtr;
        ComPtr<IFileOpenDialog> dialog;
        ComPtr<IShellItemArray> chosen;
        DWORD options = 0, count = 0;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dialog))) || FAILED(dialog->GetOptions(&options)) ||
            FAILED(dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM)) || FAILED(dialog->Show(GetForegroundWindow())) ||
            FAILED(dialog->GetResults(&chosen)) || FAILED(chosen->GetCount(&count))) return;
        const auto batch = count > 1 ? new_id() : std::string{};
        for (DWORD i = 0; i < count; ++i) {
            ComPtr<IShellItem> item;
            PWSTR path = nullptr;
            if (SUCCEEDED(chosen->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) write_file(peer, path, batch);
            CoTaskMemFree(path);
        }
    }

    // What the user did, as the page puts it.
    void act(const json &wish) {
        const auto peer = wish.at("to").get<std::string>();
        if (wish.contains("text")) {
            const auto text = wish.at("text").get<std::string>();
            if (!text.empty() && text.size() <= longest) write(peer, {{"text",text}});
        }
        if (wish.contains("pick")) pick(peer);
        if (wish.contains("files")) {
            const auto batch = wish.at("files").size() > 1 ? new_id() : std::string{};
            for (const auto &file : wish.at("files")) write_file(peer, wide(file.get<std::string>()), batch);
        }
        if (wish.contains("seen")) {
            const auto ids = receipt_ids(wish, "seen", 200);
            store::change([&](json &all) {
                for (const auto &id : ids) if (const auto message = store::find(all, peer, id);
                    message && message->at("mine") == false && !message->value("seen", false)) {
                    (*message)["seen"] = true;
                    if (message->contains("receipts")) (*message)["pendingRead"] = true;
                }
            });
        }
        if (wish.contains("reveal")) {
            auto all = store::read();
            const auto message = store::find(all, peer, wish.at("reveal").get<std::string>());
            // Only shows it. Opening what came from elsewhere is up to the user.
            if (message && message->contains("path"))
                ShellExecuteW(nullptr, nullptr, L"explorer.exe", (L"/select,\"" + wide(message->at("path").get<std::string>()) + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        }
        // The other PC keeps what it has.
        if (wish.contains("remove")) store::change([&](json &all) {
            if (all.contains(peer)) std::erase_if(all.at(peer).get_ref<json::array_t &>(), [&](const json &message) { return wish.at("remove") == true || message.at("id") == wish.at("remove"); });
        });
    }

    // --- Delivery

    // The next one that waits for this PC or phone.
    json waiting(const std::string &peer) {
        const auto all = store::read();
        if (all.contains(peer)) for (const auto &message : all.at(peer)) if (message.at("mine") == true && message.at("state") == "waiting") return message;
        return {};
    }

    void mark(const std::string &peer, const std::string &id, const char *state) {
        store::change([&](json &all) { if (const auto message = store::find(all, peer, id)) (*message)["state"] = state; });
    }

    // The sender and --show run separately. The counters vanish when the transfer stops,
    // including after a crash, and no progress update rewrites the conversation on disk.
    struct Progress {
        struct Counts { volatile LONG64 done, total; };
        chubby::LocalHandle memory;
        Counts *counts = nullptr;

        Progress(const json &message, bool sending) {
            const auto name = L"Local\\ChubbyLight.Transfer." + wide(message.at("id").get<std::string>());
            memory.reset(sending ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Counts), name.c_str())
                                 : OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str()));
            if (memory) counts = static_cast<Counts *>(MapViewOfFile(memory.get(), sending ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, sizeof(Counts)));
        }
        ~Progress() { if (counts) UnmapViewOfFile(counts); }
    };

    // Brings a file or folder, and says what has become of it.
    const char *hand_over(Talk &talk, const std::string &peer, const json &message) {
        std::error_code error;
        const fs::path path = wide(message.at("path").get<std::string>());
        if (!fs::exists(path, error)) return "gone";
        json head = {{"id",message.at("id")},{"time",message.at("time")},{"file",message.at("file")},{"receipts","push"}};
        if (message.contains("batch")) head["batch"] = message.at("batch");
        talk.say(head);
        const auto reply = talk.hear();
        if (reply.value("blocked", false)) return "blocked";
        if (reply.at("ready") != true) return "sent";
        try {
            Progress progress(message, true);
            if (progress.counts) {
                const auto size = fs::file_size(path, error);
                progress.counts->total = error ? 0 : LONG64(size);
                progress.counts->done = 0;
            }
            const auto summary = files::send(talk, path, [&](uint64_t bytes) {
                if (progress.counts) InterlockedExchangeAdd64(&progress.counts->done, LONG64(bytes));
            });
            if (talk.hear().at("ok") != true) return "failed";
            return summary.at("skipped").empty() ? "sent" : "partly";
        } catch (const std::exception &) {
            // The way broke, or the disk over there is full. It goes on where it stopped, but must not hold up the others forever.
            store::change([&](json &all) {
                const auto found = store::find(all, peer, message.at("id"));
                if (found && ((*found)["tries"] = found->value("tries", 0) + 1) >= 10) (*found)["state"] = "failed";
            });
            throw;
        }
    }

    // Brings everything that waits for one PC, in order. What it says is why it didn't work.
    std::string deliver(const std::string &peer, const std::wstring &service, bool installed) {
        std::unique_ptr<Talk> talk;
        for (;;) {
            const auto next = waiting(peer);
            const auto reads = next.is_null() ? pending_reads(peer, "push") : std::vector<std::string>{};
            if (next.is_null() && reads.empty()) return {};
            if (!talk) {
                talk = std::make_unique<Talk>(knock(service, installed));
                talk->say({{"to",peer},{"feature","Messenger"}});
                if (const auto reply = talk->hear(); reply.at("ok") != true) return reply.value("reason", "unreachable");
            }
            if (next.is_null()) {
                talk->say({{"read",reads}});
                if (receipt_ids(talk->hear(15000), "readAck") != reads) return "broken";
                acknowledge_reads(peer, reads, "push");
                continue;
            }
            const auto id = next.at("id").get<std::string>();
            if (next.contains("file")) mark(peer, id, hand_over(*talk, peer, next));
            else {
                talk->say({{"id",id},{"time",next.at("time")},{"text",next.at("text")},{"receipts","push"}});
                const auto reply = talk->hear();
                if (reply.value("blocked", false)) mark(peer, id, "blocked");
                else if (reply.at("ok") == true) mark(peer, id, "sent");
                else return "broken";
            }
        }
    }

    // For all PCs at once, so a large file for one holds up no other. Each has only one delivery at a time. Says who refused, and why.
    json deliver() {
        const auto tested = _wgetenv(L"CHUBBY_INSTALLATION");
        const std::wstring service = tested ? tested : installation();
        const auto all = store::read();
        json refused = json::object();
        std::mutex mutex;
        std::vector<std::jthread> ways;
        for (const auto &[peer, messages] : all.items()) {
            if (std::ranges::none_of(messages, [](const json &message) {
                return (message.at("mine") == true && message.at("state") == "waiting") ||
                    (message.value("pendingRead", false) && message.value("receipts", "") == std::string_view("push"));
            })) continue;
            ways.emplace_back([&refused, &mutex, peer=peer, service, tested] {
                const chubby::LocalHandle turn(CreateMutexW(nullptr, FALSE, (L"Local\\ChubbyLight.Delivery." + std::to_wstring(fs::hash_value(store::folder())) + L"." + wide(peer)).c_str()));
                if (!turn || WaitForSingleObject(turn.get(), 0) == WAIT_TIMEOUT) return;
                try {
                    if (const auto reason = deliver(peer, service, !tested); !reason.empty()) {
                        const std::lock_guard lock(mutex);
                        refused[peer] = reason;
                    }
                } catch (const std::exception &) { /* It waits for the next time. */ }
                ReleaseMutex(turn.get());
            });
        }
        ways.clear();
        return refused;
    }

    // --- The other PC brings something

    // Moves it there under a name that is still free, as Explorer does it. Never replaces anything.
    std::wstring settle(const fs::path &arrived, const fs::path &folder, const std::string &name) {
        const fs::path wanted = wide(name);
        for (int i = 1;; ++i) {
            const auto title = i == 1 ? wanted.wstring() : wanted.stem().wstring() + L" (" + std::to_wstring(i) + L")" + wanted.extension().wstring();
            if (MoveFileExW(arrived.c_str(), (folder / title).c_str(), 0)) return title;
            if (const auto error = GetLastError(); (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) || i > 9999) throw std::runtime_error(files::windowsError());
        }
    }

    constexpr uint64_t reserve = 5'000'000'000;

    // The desktop can be on another drive. Then all of it is there first, out of sight.
    std::wstring bring(const fs::path &arrived, const fs::path &folder, const std::string &name) {
        wchar_t from[MAX_PATH]{}, to[MAX_PATH]{};
        if (GetVolumePathNameW(arrived.c_str(), from, MAX_PATH) && GetVolumePathNameW(folder.c_str(), to, MAX_PATH) && !_wcsicmp(from, to)) return settle(arrived, folder, name);
        // One after the other, so each sees the room that is really left. Every PC that sends has a program of its own here.
        const chubby::LocalHandle turn(CreateMutexW(nullptr, FALSE, L"Local\\ChubbyLight.Bring"));
        if (!turn) throw std::runtime_error(files::windowsError());
        const auto got = WaitForSingleObject(turn.get(), INFINITE);
        if (got != WAIT_OBJECT_0 && got != WAIT_ABANDONED) throw std::runtime_error(files::windowsError());
        const struct Release {
            HANDLE lock;
            ~Release() { ReleaseMutex(lock); }
        } release{turn.get()};
        const bool all = fs::is_directory(arrived);
        uint64_t size = all ? 0 : fs::file_size(arrived);
        if (all) for (const auto &one : fs::recursive_directory_iterator(arrived)) if (one.is_regular_file()) size += one.file_size();
        if (!files::fits(folder, size, reserve)) throw std::runtime_error("The drive of the desktop is full");
        const auto beside = folder / wide("~" + new_id());
        if (!fs::create_directory(beside)) throw std::runtime_error("Cannot create the delivery folder");
        const struct Gone {
            const fs::path &path;
            ~Gone() { std::error_code error; fs::remove_all(path, error); }
        } gone{beside};
        SetFileAttributesW(beside.c_str(), FILE_ATTRIBUTE_HIDDEN);
        fs::copy(arrived, beside / wide(name), fs::copy_options::recursive);
        return settle(beside / wide(name), folder, name);
    }

    // Windows asks before it runs a program that says it came from elsewhere, and Office opens such a file without its macros. Archives pass it on.
    void foreign(const fs::path &file) {
        std::ofstream(file.wstring() + L":Zone.Identifier") << "[ZoneTransfer]\r\nZoneId=3\r\n";
    }

    fs::path desktop() {
        if (const auto tested = _wgetenv(L"CHUBBY_DESKTOP")) return tested;
        return place(FOLDERID_Desktop);
    }

    class Guest {
        // Supplied only by the receiving PC's service. Every channel in this guest belongs to one peer.
        const unsigned allowed;
    public:
        explicit Guest(unsigned mask) : allowed(mask) {}
        [[noreturn]] void run() {
            // Copies that nobody has gone on with for a week.
            std::error_code error;
            for (const auto &old : fs::directory_iterator(store::folder() / "arriving", error))
                if (fs::file_time_type::clock::now() - fs::last_write_time(old, error) > std::chrono::days(7)) fs::remove_all(old, error);
            receive([this](const json &order) {
                if (!order.contains("noted")) return;
                const std::lock_guard lock(mutex);
                noted = true;
                news.notify_all();
            }, [this](Talk talk, const std::string &peer) { serve(std::move(talk), peer); });
        }

    private:
        std::mutex mutex, writing;
        std::condition_variable news;
        bool noted = false;

        // The log of this PC says what others did here, but not what they wrote. It also tells the launcher to look.
        void tell(const std::string &what) {
            const std::lock_guard one(writing);
            std::unique_lock lock(mutex);
            noted = false;
            std::cout << json{{"did",what}}.dump(-1, ' ', false, json::error_handler_t::replace) << std::endl;
            news.wait_for(lock, std::chrono::seconds(5), [this] { return noted; });
        }

        // Nobody can call a phone. It asks for what waits here for it, one after another, and says which text it got last. A file has an answer of its own.
        void fetch(Talk &talk, const std::string &peer, const json &words) {
            const auto got = words.at("fetch").get<std::string>();
            bool sent = false;
            if (!got.empty()) store::change([&](json &all) {
                const auto message = store::find(all, peer, got);
                sent = message && message->at("mine") == true && message->contains("text") && message->at("state") == "waiting";
                if (sent) (*message)["state"] = "sent";
            });
            if (sent) tell("Fetched a message");
            if (words.value("receipts", "") == std::string_view("poll")) {
                const auto read = receipt_ids(words, "read");
                acknowledge_reads(peer, receipt_ids(words, "readAck"), "poll");
                if (record_reads(peer, read)) tell("Read a message");
                const auto pending = pending_reads(peer, "poll");
                if (!read.empty() || !pending.empty()) return talk.say({{"read",pending},{"readAck",read}});
            }
            // It waits for the next one, but not without a sign of life.
            for (int i = 0; i < 40; ++i, Sleep(500)) {
                const auto next = waiting(peer);
                if (next.is_null()) continue;
                if (next.contains("text")) return talk.say({{"id",next.at("id")},{"time",next.at("time")},{"text",next.at("text")},{"receipts","push"}});
                const std::string state = hand_over(talk, peer, next);
                mark(peer, next.at("id"), state.c_str());
                if (state != "gone") return tell("Fetched the file " + next.at("file").get<std::string>());
            }
            talk.say(json::object());
        }

        void serve(Talk talk, const std::string &peer) {
            for (;;) {
                const auto words = talk.hear();
                // A text, a file offer and a phone fetch are mutually exclusive. Refuse before
                // acknowledging a file, creating a staging folder or changing the conversation.
                const bool text = words.contains("text"), file = words.contains("file");
                if ((text && file) || ((text || file) && (words.contains("fetch") || words.contains("read"))))
                    throw std::runtime_error("Ambiguous delivery");
                if ((text && !(allowed & 1)) || (file && !(allowed & 2))) {
                    // ready=false means already delivered. Never send that for a refusal.
                    talk.say({{"blocked",true},{"ok",false}});
                    continue;
                }
                if (words.contains("fetch")) {
                    fetch(talk, peer, words);
                    Sleep(100);
                    continue;
                }
                if (!words.contains("id") && words.contains("read")) {
                    const auto read = receipt_ids(words, "read");
                    if (record_reads(peer, read)) tell("Read a message");
                    talk.say({{"readAck",read}});
                    continue;
                }
                if (!text && !file) throw std::runtime_error("Missing delivery");
                const auto id = words.at("id").get<std::string>();
                if (!good_id(id)) throw std::runtime_error("This is no message");
                json message = {{"id",id},{"mine",false},{"time",std::min(words.at("time").get<int64_t>(), now())},{"state","received"},{"seen",false}};
                const auto receipts = words.value("receipts", "");
                if (receipts == "push" || receipts == "poll") message["receipts"] = receipts;
                auto all = store::read();
                // The answer to the last one may have been lost.
                const bool known = store::find(all, peer, id);
                if (text) {
                    message["text"] = words.at("text").get<std::string>();
                    if (message.at("text").get_ref<const std::string &>().size() > longest) throw std::runtime_error("This is too long");
                } else {
                    const auto name = words.at("file").get<std::string>();
                    if (!files::usable(name) || name.find('/') != name.npos) throw std::runtime_error("This is no name for a file");
                    talk.say({{"ready",!known}});
                    if (known) continue;
                    // It stays out of sight until all of it is there. A copy that broke off goes on here.
                    const auto place = files::folderFor(store::folder() / "arriving" / wide(id));
                    // Nobody can fill this drive from elsewhere. Windows needs some of it, too.
                    std::error_code error;
                    files::receive(talk, place, name, UINT64_MAX, reserve);
                    const auto arrived = place / wide(name);
                    if (!fs::exists(arrived, error)) {
                        talk.say({{"ok",false}});  // It couldn't be read over there.
                        continue;
                    }
                    if (fs::is_directory(arrived)) {
                        message["folder"] = true;
                        for (const auto &one : fs::recursive_directory_iterator(arrived)) if (one.is_regular_file()) foreign(one.path());
                    } else {
                        const auto bytes = fs::file_size(arrived, error);
                        if (!error) message["bytes"] = bytes;
                        foreign(arrived);
                    }
                    const auto title = bring(arrived, files::folderFor(desktop()), name);
                    fs::remove_all(place, error);
                    if (words.contains("batch") && words.at("batch").is_string())
                        tag_photo(message, desktop() / title, words.at("batch").get_ref<const std::string &>());
                    message["file"] = narrow(title);
                    message["path"] = narrow((desktop() / title).wstring());
                }
                if (!known) {
                    store::change([&](json &now) { now[peer].push_back(message); });
                    tell(message.contains("file") ? "Sent the file " + message.at("file").get<std::string>() : "Sent a message");
                }
                talk.say({{"ok",true}});
                Sleep(100);  // Nobody writes faster than that.
            }
        }
    };
}

// Keep every transfer and receipt independent. Only the chat folds consecutive completed photos.
static void albums(json &messages) {
    for (size_t i = 0; i < messages.size();) {
        auto &first = messages[i];
        std::vector<float> ratios;
        while (i + ratios.size() < messages.size() && ratios.size() < 5) {
            const auto &one = messages[i + ratios.size()];
            if (!one.contains("batch") || one.at("batch") != first.value("batch", "") || one.at("mine") != first.at("mine") ||
                (one.at("state") != "received" && one.at("state") != "sent")) break;
            ratios.push_back(one.value("ratio", 1.f));
        }
        if (ratios.size() > 1) first["tiles"] = chubby::album(ratios);
        i += ratios.empty() ? 1 : ratios.size();
    }
}

json preview(const json &wish);

int wmain(int argc, wchar_t **argv) try {
    if (argc < 2) return 1;
    const std::wstring_view what = argv[1];
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (what == L"--session" && argc == 3) {
        const auto peer = narrow(argv[2]);
        if (peer.empty()) return 1;
        const auto recording = new_id();
        const auto dir = store::folder() / "Voice notes" / wide(recording);
        fs::create_directories(dir);
        const auto path = dir / L"Voice note.wav";
        try {
            if (record_voice(path)) {
                write(peer, {{"file","Voice note.wav"},{"path",narrow(path.wstring())},{"bytes",fs::file_size(path)},{"recording",recording}});
                std::cout << "{\"saved\":true}" << std::endl;
                return 0;
            }
        } catch (const std::exception &) {}
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove(dir, ec);
        return 1;
    }
    if (what.starts_with(L"--guest")) {
        if (argc != 2 || (what != L"--guest=1" && what != L"--guest=2" && what != L"--guest=3") ||
            GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE) return 1;
        Guest(unsigned(what.back() - L'0')).run();
    }
    json answer = {{"after",what == L"--deliver" ? "delivery" : what == L"--show" ? "" : "wish"}};
    if (what == L"--deliver") answer["refused"] = deliver();
    else if (what != L"--show") {
        const auto wish = json::parse(narrow(argv[1]));
        if (wish.contains("web")) {
            json reply = {{"ticket",wish.at("ticket")},{"card",nullptr}};
            // This process handles only this lookup. Bound slow DNS and trickling responses too.
            std::thread([] { Sleep(12000); ExitProcess(1); }).detach();
            try { reply["card"] = preview(wish); } catch (const std::exception &) {}
            std::cout << reply.dump(-1, ' ', false, json::error_handler_t::replace) << std::endl;
            return 0;
        }
        if (wish.contains("wave") || wish.contains("poster")) {
            const bool audio = wish.contains("wave");
            const auto key = audio ? "wave" : "poster";
            json reply = {{"to",wish.at("to")},{key,wish.at(key)}};
            if (audio) reply["audio"] = nullptr;
            else reply["image"] = "";
            auto all = store::read();
            const auto message = store::find(all, wish.at("to"), wish.at(key));
            if (message && message->contains("path") && !message->contains("folder")) {
                const fs::path path = wide(message->at("path").get<std::string>());
                const auto formats = audio ? L"*.mp3;*.wav;*.m4a;*.aac;*.flac;*.ogg;*.opus" : L"*.mp4;*.mov;*.webm;*.mkv;*.avi";
                if (PathMatchSpecW(path.c_str(), formats) && local_file(path)) {
                    if (audio) {
                        std::thread([] { Sleep(10000); ExitProcess(1); }).detach();
                        reply["audio"] = waveform(path);
                    } else reply["image"] = poster(path);
                }
            }
            std::cout << reply.dump() << std::endl;
            return 0;
        }
        act(wish);
    }
    answer["messages"] = store::read();
    for (auto &conversation : answer["messages"]) albums(conversation);
    for (auto &conversation : answer["messages"]) for (auto &message : conversation) {
        if (message.at("mine") != true || !message.contains("file") || message.at("state") != "waiting") continue;
        const Progress progress(message, false);
        if (progress.counts) {
            message["transferred"] = uint64_t(progress.counts->done);
            message["total"] = uint64_t(progress.counts->total);
        }
    }
    std::cout << answer.dump() << std::endl;
    return 0;
} catch (const std::exception &) { return 1; }
