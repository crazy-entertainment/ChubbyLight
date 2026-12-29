// The feature "Copy and paste": the clipboard follows the user between the PC they sit at and the PCs they watch. The same
// program runs on both sides. On the PC that watches it is a companion of its streams, on the watched one a guest.
#include "Clipboard.h"
#include "Door.h"
#include "Files.h"
#include "Pasted.h"
#include <shlobj.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <deque>
#include <future>
#include <iostream>
#include <optional>
#include <set>
#include <thread>

using nlohmann::json;
using Microsoft::WRL::ComPtr;

namespace {
    constexpr ULONGLONG late = 5000;  // A program over there may still be busy copying when the user has already left.
    constexpr ULONGLONG afterwards = 600000;  // How long the files of a stream can be pasted after it.

    // A thread that does what others leave to it, one after another. The clipboard belongs to such a thread, and so do the objects of
    // other programs. What Windows calls us for also goes this way, because an exception must not run through Windows.
    class Desk {
    public:
        // The calling thread becomes it with work().
        Desk() : id(GetCurrentThreadId()) { prepare(); }
        // Another one of its own, which begins with this.
        explicit Desk(std::function<void()> first) {
            std::promise<DWORD> ready;
            std::thread([&ready, first=std::move(first)]() mutable {
                prepare();
                OleInitialize(nullptr);
                ready.set_value(GetCurrentThreadId());
                std::exchange(first, nullptr)();
                work();
                OleUninitialize();
            }).detach();
            id = ready.get_future().get();
            own = true;
        }
        Desk(const Desk &) = delete;
        ~Desk() { if (own) PostThreadMessageW(id, WM_QUIT, 0, 0); }

        void later(std::function<void()> action) const { PostThreadMessageW(id, WM_APP, 0, reinterpret_cast<LPARAM>(new std::function<void()>(std::move(action)))); }

        // For another thread that needs the result. A program that hangs must not take it along.
        std::string at_once(std::function<std::string()> action) const {
            const auto result = std::make_shared<std::promise<std::string>>();
            auto answer = result->get_future();
            later([result, action=std::move(action)] {
                try { result->set_value(action()); }
                catch (...) { result->set_exception(std::current_exception()); }
            });
            if (answer.wait_for(std::chrono::seconds(30)) != std::future_status::ready) throw std::runtime_error("A program doesn't answer");
            return answer.get();
        }

        static int work() {
            for (MSG message; GetMessageW(&message, nullptr, 0, 0) > 0;) {
                try {
                    if (message.hwnd || message.message != WM_APP) DispatchMessageW(&message);
                    else (*std::unique_ptr<std::function<void()>>(reinterpret_cast<std::function<void()> *>(message.lParam)))();
                } catch (const std::exception &) { /* Another program keeps the clipboard, or the other PC sent nonsense. */ }
            }
            return 0;
        }

    private:
        DWORD id;
        bool own = false;
        static void prepare() {
            MSG message;
            PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);  // From here on the thread can get messages.
        }
    };

    const Desk &main_desk() {
        static const Desk desk;
        return desk;
    }
    void later(std::function<void()> action) { main_desk().later(std::move(action)); }

    // The files of one copy, for the other PC that may paste them. They only go by their number. It can't ask for a path.
    // The list is made once, when someone pastes, one line for each file.
    struct Source {
        virtual ~Source() = default;
        std::optional<std::string> listing;
        virtual std::string list() = 0;
        virtual std::string read(size_t file, uint64_t at, uint64_t size) = 0;
        // Nobody has read for a while, so nobody keeps the file open.
        virtual void rest() = 0;

    protected:
        enum Problem { none, link, closed };
        static uint64_t number(DWORD high, DWORD low) { return uint64_t(high) << 32 | low; }
        static uint64_t number(const FILETIME &time) { return number(time.dwHighDateTime, time.dwLowDateTime); }
        static void add(std::string &list, const std::string &name, uint64_t size, uint64_t time, bool folder, Problem problem = none) {
            if (list.size() > 100 * 1024 * 1024) throw std::runtime_error("These are too many files");
            list += json{name, size, time, folder, int(problem)}.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
        }
    };

    // They lie in folders of this PC.
    class Stored final : public Source {
    public:
        explicit Stored(std::vector<std::filesystem::path> files) : sources(std::move(files)) {}

        std::string list() override {
            std::string all;
            found.clear();
            for (const auto &source : sources) files::walk(source, [&](const files::Found &one) {
                WIN32_FILE_ATTRIBUTE_DATA about{};
                const auto problem = one.problem == "A link" ? link : !one.problem.empty() || !GetFileAttributesExW(one.path.c_str(), GetFileExInfoStandard, &about) ? closed : none;
                found.push_back({one.path, one.folder ? 0 : number(about.nFileSizeHigh, about.nFileSizeLow), number(about.ftLastWriteTime)});
                add(all, one.name, found.back().size, found.back().time, one.folder, problem);
            });
            return all;
        }

        std::string read(size_t file, uint64_t at, uint64_t size) override {
            const auto &item = found.at(file);
            if (at > item.size || size > item.size - at) throw std::runtime_error("There is no such part");
            if (file != current || !opened) {
                opened.reset(CreateFileW(item.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
                if (opened.get() == INVALID_HANDLE_VALUE) {
                    (void)opened.release();
                    throw std::runtime_error(files::windowsError());
                }
                current = file;
            }
            std::string data(size_t(size), '\0');
            LARGE_INTEGER place;
            place.QuadPart = LONGLONG(at);
            FILETIME time{};
            DWORD count = 0;
            // A copy that broke off must not go on with another version of the file.
            if (!GetFileTime(opened.get(), nullptr, nullptr, &time) || number(time) != item.time || !SetFilePointerEx(opened.get(), place, nullptr, FILE_BEGIN) ||
                !ReadFile(opened.get(), data.data(), DWORD(size), &count, nullptr) || count != size) {
                opened.reset();
                throw std::runtime_error("The file has changed");
            }
            return data;
        }

        void rest() override { opened.reset(); }

    private:
        struct Item {
            std::filesystem::path path;
            uint64_t size, time;
        };
        const std::vector<std::filesystem::path> sources;
        std::vector<Item> found;
        size_t current = 0;
        chubby::LocalHandle opened;
    };

    // Another program hands them out, one after another. That has a thread of its own, because the other program can hang.
    class Handed final : public Source {
    public:
        std::string list() override {
            return desk->at_once([hand=hand] {
                Medium medium;
                hand->get(CFSTR_FILEDESCRIPTORW, -1, TYMED_HGLOBAL, medium);
                const auto group = static_cast<const FILEGROUPDESCRIPTORW *>(GlobalLock(medium.hGlobal));
                const auto room = (GlobalSize(medium.hGlobal) - offsetof(FILEGROUPDESCRIPTORW, fgd)) / sizeof(FILEDESCRIPTORW);
                std::string all;
                for (UINT i = 0; i < group->cItems && i < room; ++i) {
                    const auto &file = group->fgd[i];
                    const bool folder = (file.dwFlags & FD_ATTRIBUTES) && (file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
                    auto size = number(file.nFileSizeHigh, file.nFileSizeLow);
                    if (!folder && !(file.dwFlags & FD_FILESIZE)) {
                        STATSTG about{};
                        if (SUCCEEDED(hand->open(i)->Stat(&about, STATFLAG_NONAME))) size = about.cbSize.QuadPart;
                    }
                    auto name = narrow(std::wstring(file.cFileName, wcsnlen(file.cFileName, MAX_PATH)));
                    std::ranges::replace(name, '\\', '/');
                    add(all, name, folder ? 0 : size, file.dwFlags & FD_WRITESTIME ? number(file.ftLastWriteTime) : 0, folder);
                }
                GlobalUnlock(medium.hGlobal);
                return all;
            });
        }

        std::string read(size_t file, uint64_t at, uint64_t size) override {
            return desk->at_once([hand=hand, file, at, size] {
                if (!hand->stream || hand->current != file) {
                    hand->stream = hand->open(file);
                    hand->current = file;
                }
                std::string data(size_t(size), '\0');
                LARGE_INTEGER place;
                place.QuadPart = LONGLONG(at);
                ULONG count = 0;
                if (FAILED(hand->stream->Seek(place, STREAM_SEEK_SET, nullptr)) || FAILED(hand->stream->Read(data.data(), ULONG(size), &count)) || count != size) {
                    hand->stream.Reset();
                    throw std::runtime_error("The program doesn't give this file any more");
                }
                return data;
            });
        }

        void rest() override { desk->later([hand=hand] { hand->stream.Reset(); }); }
        ~Handed() override { desk->later([hand=hand] { hand->stream.Reset(), hand->source.Reset(); }); }

    private:
        struct Medium : STGMEDIUM {
            Medium() : STGMEDIUM{} {}
            ~Medium() { ReleaseStgMedium(this); }
        };
        struct Hand {
            ComPtr<IDataObject> source;
            ComPtr<IStream> stream;
            size_t current = 0;

            void get(const wchar_t *format, LONG index, DWORD kinds, Medium &medium) const {
                FORMATETC wanted{CLIPFORMAT(RegisterClipboardFormatW(format)), nullptr, DVASPECT_CONTENT, index, kinds};
                if (!source || FAILED(source->GetData(&wanted, &medium))) throw std::runtime_error("The program doesn't give these files any more");
            }

            ComPtr<IStream> open(size_t file) const {
                Medium medium;
                get(CFSTR_FILECONTENTS, LONG(file), TYMED_ISTREAM | TYMED_HGLOBAL, medium);
                ComPtr<IStream> result;
                if (medium.tymed == TYMED_ISTREAM) result = medium.pstm;
                else if (SUCCEEDED(CreateStreamOnHGlobal(medium.hGlobal, TRUE, &result))) medium.tymed = TYMED_NULL;  // Now the stream frees it.
                if (!result) throw std::runtime_error("The program doesn't give this file");
                return result;
            }
        };
        const std::shared_ptr<Hand> hand = std::make_shared<Hand>();
        const std::unique_ptr<Desk> desk = std::make_unique<Desk>([hand=hand] { OleGetClipboard(&hand->source); });
    };

    // The other PC of one stream. All but answer() belongs to the main thread.
    class Peer final : public Link::Side {
    public:
        Peer(std::string its, bool guest) : id(std::move(its)), companion(!guest) {}
        Link link{*this};
        const std::string id;
        const bool companion;
        std::function<void()> arrived;
        bool watched = false;  // Only for a guest: whether the stream is still there.
        std::atomic<ULONGLONG> served = 0;  // When the other PC last got a part of a file.

        // The user is in the picture of the watched PC, or has just left it.
        void present(bool now) {
            if (here && !now) left = GetTickCount64();
            here = now;
        }
        bool close() const { return (companion || watched) && (here || (left && GetTickCount64() - left < late)); }

        // Regularly.
        void rest() {
            if (GetTickCount64() - served < 30000) return;
            // While someone asks for files, answer() has the lock.
            if (const std::unique_lock lock(giving, std::try_to_lock); lock) for (const auto &[copy, files] : offers) files->rest();
        }

        // Its stream is long over.
        void forget() {
            link.end();
            const std::lock_guard lock(giving);
            offers.clear();
        }

        // Sends what is in the clipboard here, unless the other PC has it already. If that fails, the timer tries again.
        void send() {
            const auto number = GetClipboardSequenceNumber();
            if (number == seen) return;
            auto copy = clipboard::take();
            seen = number;
            if (!copy || copy->id == last || copy->id.starts_with(id + ".")) return;
            last = copy->id;
            mine = true;
            if (copy->any()) {
                std::unique_ptr<Source> files;
                if (copy->handed) files = std::make_unique<Handed>();
                else files = std::make_unique<Stored>(copy->files);
                std::lock_guard lock(giving);
                offers.emplace_back(copy->id, std::move(files));
                if (offers.size() > 5) offers.pop_front();  // Someone may still be pasting an older one.
            }
            link.bring({{"copy",copy->id},{"files",copy->any()},{"formats",copy->formats}}, std::move(copy->data), [this, sent=copy->id](bool good) {
                if (!good) later([this, sent] {
                    if (last != sent) return;
                    last.clear();
                    seen = 0;
                });
            });
        }

        // A password that was cleared here must not stay over there, wherever the user is by now. The timer tries until it worked.
        void cleared() {
            if (!mine || last.empty() || !clipboard::empty()) return;
            const auto gone = std::exchange(last, {});
            link.bring({{"clear",gone}}, {}, [this, gone](bool good) {
                if (!good) later([this, gone] { if (last.empty()) last = gone; });
            });
        }
        // Whether the other PC still has something from here that might have to be cleared.
        bool lent() const { return mine && !last.empty(); }

        void told(const json &line) override {
            // Where the user is, only the PC they sit at can know.
            if (companion || !line.contains("here") || waiting > 100) return;
            ++waiting;
            later([this, now=line.at("here").get<bool>()] {
                --waiting;
                present(now);
            });
        }

        void connected() override {
            // The user may have come or gone while there was no connection.
            if (companion) later([this] { link.tell({{"here",here}}); });
        }

        std::string answer(const json &question, const std::string &data) override {
            if (question.contains("list") || question.contains("read")) return give(question);
            if (question.contains("clear")) return main_desk().at_once([id=question.at("clear").get<std::string>()] {
                clipboard::clear(id);
                return "";
            });
            const auto copy = question.at("copy").get<std::string>();
            const bool files = question.at("files").get<bool>();
            if (copy.empty() || copy.size() > 200) throw std::runtime_error("This is no copy");
            const auto accepted = main_desk().at_once([this, copy, files, formats=question.at("formats"), data] {
                if (companion ? !close() : !watched) throw std::runtime_error("Not now");
                if (files ? clipboard::mode() != clipboard::Mode::everything : !clipboard::put(copy, formats, data)) return "";
                last = copy;
                mine = false;
                return "accepted";
            });
            if (accepted.empty()) return ""; // A filtered copy is final. The sender needn't retry it.
            if (files) pasted::offer(link, copy);
            later([this] { if (arrived) arrived(); });
            return "";
        }

    private:
        bool here = false, mine = false;
        ULONGLONG left = 0;
        std::string last;  // The copy that both PCs have, and in mine whether it came from here.
        DWORD seen = 0;
        std::atomic<int> waiting = 0;
        std::mutex giving;
        std::deque<std::pair<std::string, std::unique_ptr<Source>>> offers;  // Only for this PC. Others get their own.

        std::string give(const json &question) {
            if (clipboard::mode() != clipboard::Mode::everything) throw std::runtime_error("File sharing is off");
            const std::lock_guard lock(giving);
            const bool list = question.contains("list");
            const auto copy = question.at(list ? "list" : "read").get<std::string>();
            const auto offer = std::ranges::find(offers, copy, [](const auto &one) { return one.first; });
            if (offer == offers.end()) throw std::runtime_error("This copy is too old");
            // The numbers of the files stay the same for a copy.
            auto &files = *offer->second;
            if (list) {
                if (!files.listing) files.listing = files.list();
                return *files.listing;
            }
            const auto size = question.at("size").get<uint64_t>();
            if (size > 1024 * 1024) throw std::runtime_error("There is no such part");
            auto data = files.read(question.at("file").get<size_t>(), question.at("at").get<uint64_t>(), size);
            if (!data.empty()) served = GetTickCount64();
            return data;
        }
    };

    // On the watched PC. The service tells it about each channel of the one PC that watches, and whether it still does.
    int guest() {
        static std::unique_ptr<Peer> peer;
        static bool watched = false, working = false;
        static const auto look = [] {
            if (!peer) return;
            peer->rest();
            peer->cleared();
            if (peer->close()) peer->send();
        };
        clipboard::start([] { later(look); });
        SetTimer(nullptr, 0, 2000, [](HWND, UINT, UINT_PTR, DWORD) {
            later(look);
            // As long as files are on their way, the service leaves it alone, also long after the stream.
            const bool now = pasted::reading() || (peer && peer->served && GetTickCount64() - peer->served < 30000);
            if (now != std::exchange(working, now)) std::cout << json{{"tasks",now ? json::array({"Copying files"}) : json::array()}}.dump() << std::endl;
        });
        std::thread([] {
            for (std::string line; std::getline(std::cin, line);) {
                const auto order = json::parse(line);
                if (order.contains("watched")) later([now=order.at("watched").get<bool>()] {
                    watched = now;
                    if (peer) peer->watched = now;
                });
                const auto channel = order.value("channel", std::string{});
                if (!channel.empty()) std::thread([channel] {
                    try {
                        auto pipe = chubby::LocalPipe::connect({channel.begin(), channel.end()});
                        if (!pipe) return;
                        const auto talk = std::make_shared<Talk>(std::move(pipe));
                        const auto greeting = talk->hear();
                        later([talk, greeting] {
                            if (!peer) {
                                peer = std::make_unique<Peer>(greeting.at("from").get<std::string>(), true);
                                peer->watched = watched;
                            }
                            clipboard::belongs_to(greeting.at("to").get<std::string>());
                            std::thread([talk] { peer->link.serve(talk); }).detach();
                        });
                    } catch (const std::exception &) { /* It left again. */ }
                }).detach();
            }
            ExitProcess(0);
        }).detach();
        return Desk::work();
    }

    // On the PC that watches, for all its streams.
    struct Companion {
        std::wstring service;
        bool installed;
        std::string self;
        std::map<std::string, std::unique_ptr<Peer>> peers;  // Files from an earlier stream may still be in the clipboard.
        std::map<DWORD, std::string> windows;
        std::set<std::string> watched;
        std::map<std::string, ULONGLONG> over;  // When the stream of a PC ended.
        Peer *current = nullptr;
        std::mutex mutex;
        DWORD front = 0;  // Only a test says what is in front. Its desktop has no foreground.

        void look() {
            DWORD process = front;
            if (installed) GetWindowThreadProcessId(GetForegroundWindow(), &process);
            const auto found = windows.find(process);
            const auto next = found == windows.end() ? nullptr : peers.at(found->second).get();
            if (next == current) return;
            const auto before = std::exchange(current, next);
            if (before) before->present(false), before->link.tell({{"here",false}});
            if (current) current->present(true), current->link.tell({{"here",true}});
            send();
        }

        void send() { if (current) current->send(); }

        void connect(Peer &peer) {
            for (;; Sleep(1000)) {
                {
                    std::lock_guard lock(mutex);
                    if (!watched.contains(peer.id) && !over.contains(peer.id)) continue;
                }
                try {
                    const auto talk = std::make_shared<Talk>(knock(service, installed));
                    talk->say({{"to",peer.id},{"feature","Copy and paste"}});
                    if (talk->hear().at("ok") == true) peer.link.serve(talk, {{"from",self},{"to",peer.id}});
                    else Sleep(15000);  // Switched off or not there. That rarely changes during a stream.
                } catch (const std::exception &) { /* Again in a moment. */ }
            }
        }

        void watching(const json &order) {
            if (self.empty()) clipboard::belongs_to(self = order.at("self").get<std::string>());
            front = order.value("front", DWORD(0));
            windows.clear();
            {
                std::lock_guard lock(mutex);
                for (const auto &id : watched) over[id] = GetTickCount64();
                watched.clear();
                for (const auto &stream : order.at("watching")) {
                    const auto id = stream.at("peer").get<std::string>();
                    watched.insert(id);
                    over.erase(id);
                    for (const auto &process : stream.at("windows")) windows[process.get<DWORD>()] = id;
                    auto &peer = peers[id];
                    if (peer) continue;
                    peer = std::make_unique<Peer>(id, false);
                    // What arrives from one PC may be on its way to the next one that the user went to.
                    peer->arrived = [this, peer=peer.get()] { if (current != peer) send(); };
                    std::thread([this, &peer=*peer] { connect(peer); }).detach();
                }
            }
            look();
        }

        // After a stream its files can still be pasted for a while, and a password from here may have to be cleared over there.
        void rest() {
            std::vector<Peer *> finished;
            {
                std::lock_guard lock(mutex);
                std::erase_if(over, [&](const auto &stream) {
                    const auto peer = peers.at(stream.first).get();
                    const bool busy = pasted::reading() || (peer->served && GetTickCount64() - peer->served < 30000);
                    if (busy || (GetTickCount64() - stream.second < afterwards && (pasted::offering() || peer->lent()))) return false;
                    finished.push_back(peer);
                    return true;
                });
                if (watched.empty() && over.empty()) ExitProcess(0);
            }
            for (const auto peer : finished) peer->forget();
            for (const auto &[id, peer] : peers) peer->rest();
        }
    } companion;

    int accompany(const std::wstring &installation, bool tested) {
        companion.service = installation;
        companion.installed = !tested;
        clipboard::start([] {
            later([] {
                for (const auto &[id, peer] : companion.peers) peer->cleared();
                companion.send();
            });
        });
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, [](HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) { later([] { companion.look(); }); }, 0, 0, WINEVENT_OUTOFCONTEXT);
        SetTimer(nullptr, 0, 2000, [](HWND, UINT, UINT_PTR, DWORD) {
            later([] {
                companion.rest();
                companion.look();
                companion.send();
            });
        });
        std::thread([] {
            for (std::string line; std::getline(std::cin, line);) later([order=json::parse(line)] {
                companion.watching(order);
                companion.rest();
            });
            ExitProcess(0);
        }).detach();
        return Desk::work();
    }
}

int wmain(int argc, wchar_t **argv) try {
    if (argc == 2 && std::wstring_view(argv[1]).starts_with(L"--mode")) {
        const std::wstring_view option(argv[1]);
        const bool ok = option == L"--mode" || (option.size() == 7 && option[6] >= L'0' && option[6] <= L'2' &&
            clipboard::setMode(clipboard::Mode(option[6] - L'0')));
        std::cout << json{{"mode",DWORD(clipboard::mode())},{"ok",ok}}.dump() << std::endl;
        return ok ? 0 : 1;
    }
    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE || argc < 2) return 1;
    main_desk();
    if (const auto home = _wgetenv(L"USERPROFILE")) SetCurrentDirectoryW(home);
    if (!wcscmp(argv[1], L"--guest")) return guest();
    const auto tested = _wgetenv(L"CHUBBY_INSTALLATION");
    return accompany(tested ? tested : installation(), tested != nullptr);
} catch (const std::exception &) { return 1; }
