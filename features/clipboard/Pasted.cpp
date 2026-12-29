#include "Pasted.h"
#include "Clipboard.h"
#include "Files.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/implements.h>
#include <atomic>
#include <future>
#include <sstream>
#include <thread>

using nlohmann::json;
using namespace Microsoft::WRL;

namespace pasted {
    namespace {
        constexpr uint64_t piece = 1024 * 1024;
        std::atomic<int> streams = 0;
        std::atomic<bool> offered = false;

        struct Item {
            int number;  // On the other PC.
            std::wstring name;
            uint64_t size, time;
            bool folder;
        };

        // An answer from the other PC that is on its way.
        struct Coming {
            std::future<std::string> result;
            std::shared_ptr<void> here;

            void ask(Link &link, const json &question) {
                if (clipboard::mode() != clipboard::Mode::everything) throw std::runtime_error("File sharing is off");
                here = {CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle};
                std::promise<std::string> promise;
                result = promise.get_future();
                // Nobody waits for it if the user cancels.
                std::thread([&link, question, here=here, promise=std::move(promise)]() mutable {
                    try { promise.set_value(link.ask(question)); }
                    catch (...) { promise.set_exception(std::current_exception()); }
                    SetEvent(here.get());
                }).detach();
            }

            // Whoever copies something else meanwhile sends a message to this thread and waits for it, and so does everybody after
            // them. So it answers such messages while it waits for the network. Calls of other programs stay for later.
            std::string wait() {
                const HANDLE event = here.get();
                while (result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                    MsgWaitForMultipleObjectsEx(1, &event, INFINITE, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
                    MSG message;
                    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
                }
                return result.get();
            }
        };

        // What couldn't be copied must not be missing without a word. The user looks for it where they pasted.
        void tell(const std::vector<std::string> &problems) {
            if (problems.empty()) return;
            std::string text;
            for (size_t i = 0; i < problems.size() && i < 10; ++i) text += "\n" + problems[i];
            if (problems.size() > 10) text += "\nand " + std::to_string(problems.size() - 10) + " more";
            std::thread([text=wide("These can't be copied:\n" + text)] {
                MessageBoxW(nullptr, text.c_str(), L"ChubbyLight", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
            }).detach();
        }

        HGLOBAL memory(const void *data, size_t size) {
            const auto handle = GlobalAlloc(GMEM_MOVEABLE, size);
            if (handle) {
                std::memcpy(GlobalLock(handle), data, size);
                GlobalUnlock(handle);
            }
            return handle;
        }

        // One file. It gets the next piece while the program still writes the one before.
        class Stream final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IStream> {
        public:
            Stream(Link &other, const std::string &id, const Item &file) : link(other), copy(id), item(file) { ++streams; }
            ~Stream() override { --streams; }

            STDMETHODIMP Read(void *to, ULONG wanted, ULONG *read) override {
                ULONG count = 0;
                HRESULT result = S_OK;
                try {
                    while (count < wanted && at < item.size) {
                        if (at < start || at >= start + bytes.size()) load();
                        const auto part = std::min<uint64_t>(wanted - count, start + bytes.size() - at);
                        std::memcpy(static_cast<char *>(to) + count, bytes.data() + (at - start), size_t(part));
                        count += ULONG(part);
                        at += part;
                    }
                    if (count < wanted) result = S_FALSE;
                } catch (const std::exception &) { result = HRESULT_FROM_WIN32(ERROR_NETNAME_DELETED); }
                if (read) *read = count;
                return result;
            }

            STDMETHODIMP Seek(LARGE_INTEGER distance, DWORD origin, ULARGE_INTEGER *position) override {
                const auto base = origin == STREAM_SEEK_SET ? 0 : origin == STREAM_SEEK_CUR ? int64_t(at) : int64_t(item.size);
                if (base + distance.QuadPart < 0) return STG_E_INVALIDFUNCTION;
                at = uint64_t(base + distance.QuadPart);
                if (position) position->QuadPart = at;
                return S_OK;
            }

            STDMETHODIMP Stat(STATSTG *about, DWORD flags) override {
                *about = {};
                about->type = STGTY_STREAM;
                about->cbSize.QuadPart = item.size;
                about->mtime = {DWORD(item.time), DWORD(item.time >> 32)};
                about->grfMode = STGM_READ;
                if (!(flags & STATFLAG_NONAME)) return SHStrDupW(item.name.c_str(), &about->pwcsName);
                return S_OK;
            }

            STDMETHODIMP Write(const void *, ULONG, ULONG *) override { return STG_E_ACCESSDENIED; }
            STDMETHODIMP SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
            STDMETHODIMP CopyTo(IStream *, ULARGE_INTEGER, ULARGE_INTEGER *, ULARGE_INTEGER *) override { return E_NOTIMPL; }
            STDMETHODIMP Commit(DWORD) override { return S_OK; }
            STDMETHODIMP Revert() override { return E_NOTIMPL; }
            STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
            STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
            STDMETHODIMP Clone(IStream **) override { return E_NOTIMPL; }

        private:
            Link &link;
            const std::string copy;
            const Item item;
            uint64_t at = 0, start = 0, ahead = 0;
            std::string bytes;
            Coming next;

            uint64_t size(uint64_t from) const { return std::min(piece, item.size - from); }
            void fetch(uint64_t from) { next.ask(link, {{"read",copy},{"file",item.number},{"at",from},{"size",size(from)}}); }

            void load() {
                if (!next.result.valid() || ahead != at) fetch(at);
                bytes = next.wait();
                if (bytes.size() != size(at)) throw std::runtime_error("The other PC sent something else");
                start = at;
                ahead = start + bytes.size();
                if (ahead < item.size) fetch(ahead);
            }
        };

        class Files final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDataObject, IDataObjectAsyncCapability> {
        public:
            Files(Link &other, const std::string &id) : link(other), copy(id) {}

            STDMETHODIMP GetData(FORMATETC *format, STGMEDIUM *medium) override try {
                *medium = {};
                if (clipboard::mode() != clipboard::Mode::everything) return E_ACCESSDENIED;
                if (const auto known = QueryGetData(format); known != S_OK) return known;
                medium->tymed = TYMED_HGLOBAL;
                if (format->cfFormat == effect) {
                    const DWORD copying = DROPEFFECT_COPY;
                    medium->hGlobal = memory(&copying, sizeof(copying));
                } else if (format->cfFormat == clipboard::mark()) medium->hGlobal = memory(copy.c_str(), copy.size() + 1);
                else if (format->cfFormat == descriptor) medium->hGlobal = describe();
                else {
                    if (format->lindex < 0 || size_t(format->lindex) >= items.size()) return DV_E_LINDEX;
                    medium->tymed = TYMED_ISTREAM;
                    medium->pstm = Make<Stream>(link, copy, items[size_t(format->lindex)]).Detach();
                    return medium->pstm ? S_OK : E_OUTOFMEMORY;
                }
                return medium->hGlobal ? S_OK : E_OUTOFMEMORY;
            } catch (const std::exception &) { return HRESULT_FROM_WIN32(ERROR_NETNAME_DELETED); }

            STDMETHODIMP QueryGetData(FORMATETC *format) override {
                const bool contents = format->cfFormat == content;
                if (!contents && format->cfFormat != descriptor && format->cfFormat != effect && format->cfFormat != clipboard::mark()) return DV_E_FORMATETC;
                return format->tymed & (contents ? TYMED_ISTREAM : TYMED_HGLOBAL) ? S_OK : DV_E_TYMED;
            }

            STDMETHODIMP EnumFormatEtc(DWORD direction, IEnumFORMATETC **formats) override {
                if (direction != DATADIR_GET) return E_NOTIMPL;
                const FORMATETC all[] = {{CLIPFORMAT(descriptor), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}, {CLIPFORMAT(content), nullptr, DVASPECT_CONTENT, -1, TYMED_ISTREAM},
                                         {CLIPFORMAT(effect), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}, {CLIPFORMAT(clipboard::mark()), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
                return SHCreateStdEnumFmtEtc(UINT(std::size(all)), all, formats);
            }

            STDMETHODIMP GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
            STDMETHODIMP GetCanonicalFormatEtc(FORMATETC *, FORMATETC *to) override { to->ptd = nullptr; return E_NOTIMPL; }
            STDMETHODIMP SetData(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }
            STDMETHODIMP DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override { return OLE_E_ADVISENOTSUPPORTED; }
            STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
            STDMETHODIMP EnumDAdvise(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

            // Explorer then copies in the background, and its window stays usable.
            STDMETHODIMP SetAsyncMode(BOOL) override { return S_OK; }
            STDMETHODIMP GetAsyncMode(BOOL *possible) override { *possible = VARIANT_TRUE; return S_OK; }
            STDMETHODIMP StartOperation(IBindCtx *) override { working = true; return S_OK; }
            STDMETHODIMP InOperation(BOOL *now) override { *now = working ? VARIANT_TRUE : VARIANT_FALSE; return S_OK; }
            STDMETHODIMP EndOperation(HRESULT, IBindCtx *, DWORD) override { working = false; return S_OK; }

        private:
            Link &link;
            const std::string copy;
            std::vector<Item> items;
            bool listed = false, working = false;
            ULONGLONG failed = 0;
            const UINT descriptor = RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW), content = RegisterClipboardFormatW(CFSTR_FILECONTENTS),
                       effect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);

            // Only when someone pastes, as a large folder takes a moment to look through. Programs ask for files by their place in this
            // list, also several at once, so it stays as it is for this copy. A file that changes later can't be pasted any more.
            void list() {
                if (listed) return;
                // Windows asks again at once if it got nothing. The user pastes again if they want another try.
                if (failed && GetTickCount64() - failed < 5000) throw std::runtime_error("The other PC didn't give these files");
                Coming answer;
                answer.ask(link, {{"list",copy}});
                std::vector<std::string> problems;
                std::vector<Item> found;
                int number = -1;
                try {
                    std::istringstream lines(answer.wait());
                    if (listed) return;  // Another program asked meanwhile.
                    for (std::string line; std::getline(lines, line);) {
                        if (++number >= 200000) throw std::runtime_error("These are too many files at once");
                        if (line.size() > 4096) throw std::runtime_error("The other PC sent nonsense");
                        const auto entry = json::parse(line, [](int depth, auto, auto &) { return depth < 2 ? true : throw std::runtime_error("The other PC sent nonsense"); });
                        const auto name = entry.at(0).get<std::string>();
                        auto path = wide(name);
                        std::ranges::replace(path, L'/', L'\\');
                        try {
                            // The other PC only gets to choose one of our own phrases.
                            if (const auto problem = entry.at(4).get<int>()) throw std::runtime_error(problem == 1 ? "This is only a link" : "Windows on the other PC doesn't let anyone read it");
                            if (!files::usable(name)) throw std::runtime_error("Windows can't use this name");  // Explorer would follow it out of the folder it pastes into.
                            if (path.size() >= MAX_PATH) throw std::runtime_error("The name is too long");
                            found.push_back({number, path, entry.at(1).get<uint64_t>(), entry.at(2).get<uint64_t>(), entry.at(3).get<bool>()});
                        } catch (const std::runtime_error &error) {
                            // Neither line breaks nor anything else that could make a text of its own out of a name.
                            auto shown = path.substr(path.size() > 80 ? path.size() - 80 : 0);
                            std::ranges::replace_if(shown, [](wchar_t c) { return !iswprint(c); }, L'?');
                            if (problems.size() < 1000) problems.push_back(narrow(shown) + ": " + error.what());
                        }
                    }
                } catch (const std::exception &) {
                    failed = GetTickCount64();
                    tell({number >= 200000 ? "More than 200,000 files at once. Copy them in parts." : "The other PC doesn't give these files. Copy them there again."});
                    throw;
                }
                items = std::move(found);
                listed = true;
                tell(problems);
            }

            HGLOBAL describe() {
                list();
                std::vector<char> data(std::max(sizeof(FILEGROUPDESCRIPTORW), offsetof(FILEGROUPDESCRIPTORW, fgd) + items.size() * sizeof(FILEDESCRIPTORW)));
                const auto group = reinterpret_cast<FILEGROUPDESCRIPTORW *>(data.data());
                group->cItems = UINT(items.size());
                for (size_t i = 0; i < items.size(); ++i) {
                    auto &file = group->fgd[i];
                    const auto &item = items[i];
                    file.dwFlags = FD_ATTRIBUTES | FD_PROGRESSUI | FD_UNICODE | (item.time ? FD_WRITESTIME : 0) | (item.folder ? 0 : FD_FILESIZE);
                    // Nothing arrives hidden or with other special marks. The user sees everything that came.
                    file.dwFileAttributes = item.folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                    file.ftLastWriteTime = {DWORD(item.time), DWORD(item.time >> 32)};
                    file.nFileSizeHigh = DWORD(item.size >> 32);
                    file.nFileSizeLow = DWORD(item.size);
                    wcscpy_s(file.cFileName, item.name.c_str());
                }
                return memory(data.data(), data.size());
            }
        };
    }

    namespace {
        struct Order {
            Link &link;
            const std::string &copy;
            std::promise<bool> done;
        };

        DWORD shelf() {
            static std::promise<DWORD> ready;
            static const auto id = [] {
                std::thread([] {
                    MSG message;
                    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
                    OleInitialize(nullptr);
                    SetTimer(nullptr, 0, 500, nullptr);
                    ready.set_value(GetCurrentThreadId());
                    ComPtr<IDataObject> current;
                    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                        if (message.message == WM_TIMER && !message.hwnd && current && OleIsCurrentClipboard(current.Get()) != S_OK) {
                            current.Reset();  // Something else was copied since.
                            offered = false;
                        } else if (message.message == WM_APP && !message.hwnd) {
                            auto &order = *reinterpret_cast<Order *>(message.lParam);
                            const auto next = Make<Files>(order.link, order.copy);
                            bool good = false;
                            for (int i = 0; i < 50 && !(good = SUCCEEDED(OleSetClipboard(next.Get()))); ++i) Sleep(20);
                            if (good) {
                                current = next;
                                offered = true;
                            }
                            order.done.set_value(good);
                        } else DispatchMessageW(&message);
                    }
                }).detach();
                return ready.get_future().get();
            }();
            return id;
        }
    }

    void offer(Link &link, const std::string &copy) {
        Order order{link, copy};
        PostThreadMessageW(shelf(), WM_APP, 0, reinterpret_cast<LPARAM>(&order));
        if (!order.done.get_future().get()) throw std::runtime_error("Another program keeps the clipboard");
    }

    bool offering() { return offered; }
    int reading() { return streams; }
}
