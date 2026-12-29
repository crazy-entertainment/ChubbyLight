#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>
#include "publisher.h"
#include "opening.h"
#ifndef CHUBBY_PUBLISHER
#include "windows_install.h"
#endif
#include "../core/version.h"

namespace fs = std::filesystem;
using Bytes = std::span<const UCHAR>;
using Hash = std::array<UCHAR, 32>;

// An installed version checks the next one, so a new format means that every PC needs the new file by hand once.
constexpr ULONG format = 0x38504c43;  // CLP8
// The last four bytes of a package say which features it brings, and whether it is the public installer.
constexpr ULONG publisherFlag = 0x80000000;
constexpr size_t maxInvitation = 1024 * 1024;
struct Trailer { ULONG inventorySize, invitationSize; Hash invitationHash; };
static_assert(sizeof(Trailer) == 40);
struct File { std::string name; Bytes data; };

static void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

// Verified resource names can exceed MAX_PATH inside the private staging directory.
static fs::path resourceRoot(const fs::path &root) {
    auto path = fs::absolute(root).lexically_normal().wstring();
    if (path.starts_with(L"\\\\?\\")) return path;
    if (path.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

struct Mapping {
    Bytes data;
    HANDLE file;
    explicit Mapping(const fs::path &path, size_t limit = SIZE_MAX) {
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        require(file != INVALID_HANDLE_VALUE, "Cannot open file");
        LARGE_INTEGER size{};
        HANDLE mapping = nullptr;
        if (GetFileSizeEx(file, &size)) {
            if (!size.QuadPart && !limit) return;  // A signed zero-length file still needs an open handle.
            if (size.QuadPart > 0 && size_t(size.QuadPart) <= limit)
                mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        }
        if (!mapping) CloseHandle(file);
        require(mapping != nullptr, "Invalid file size or mapping");
        auto bytes = static_cast<const UCHAR *>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
        CloseHandle(mapping);
        if (!bytes) CloseHandle(file);
        require(bytes != nullptr, "Cannot map file");
        data = Bytes(bytes, size_t(size.QuadPart));
    }
    Mapping(const Mapping &) = delete;
    Mapping &operator=(const Mapping &) = delete;
    ~Mapping() { if (!data.empty()) UnmapViewOfFile(data.data()); CloseHandle(file); }
};

// A file of this release and the features that bring it. One of them is enough. None means the base.
struct Entry {
    std::string name;
    ULONG features;
    ULONG size;
    Hash hash;
    bool wanted(ULONG selection) const { return !features || (features & selection); }
};

struct Package {
    std::vector<Entry> list;
    std::vector<File> files;
    Bytes content, invitation, signedInventory;
    ULONG release;
    ULONGLONG built;  // In seconds since 1970. For people, nothing is decided by it.
    // Hold verified sources open until the exact same bytes have been copied.
    std::deque<Mapping> installedFiles;
};

static Hash digest(Bytes bytes) {
    Hash hash{};
    require(bytes.size() <= MAXDWORD &&
            BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(bytes.data()),
                       ULONG(bytes.size()), hash.data(), ULONG(hash.size())) == 0, "Hash failed");
    return hash;
}

static Bytes take(Bytes &bytes, size_t count) {
    require(count <= bytes.size(), "Incomplete package");
    auto part = bytes.first(count);
    bytes = bytes.subspan(count);
    return part;
}

template<class T> static T read(Bytes &bytes) {
    T value;
    memcpy(&value, take(bytes, sizeof(value)).data(), sizeof(value));
    return value;
}

static ULONG selectionOf(Bytes file) {
    require(file.size() >= sizeof(ULONG), "Incomplete package");
    file = file.last(sizeof(ULONG));
    return read<ULONG>(file);
}

// Publisher paths are ASCII, slash-separated and relative to a new install root.
static constexpr bool safeName(std::string_view name) {
    if (name.empty() || name.size() > 1024 ||
        name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._- +@()/") != name.npos) return false;
    while (true) {
        auto slash = name.find('/');
        auto part = name.substr(0, slash);
        if (part.empty() || part.size() > 255 || part.back() == '.' || part.back() == ' ') return false;
        auto base = part.substr(0, part.find('.'));
        if (base.ends_with(" ") || base == "CON" || base == "AUX" || base == "PRN" || base == "NUL" ||
            (base.size() == 4 && (base.starts_with("COM") || base.starts_with("LPT")) &&
             base[3] >= '0' && base[3] <= '9')) return false;
        if (slash == name.npos) return true;
        name.remove_prefix(slash + 1);
    }
}

static_assert(safeName("QML/CONTROLS/ICON@2X.PNG") && !safeName("/ROOT") && !safeName("C:/FILE") &&
              !safeName("../ESCAPE") && !safeName("A/../B") && !safeName("A\\B") &&
              !safeName("A/PRN.TXT") && !safeName("C:FILE") && !safeName("//SERVER/FILE"));

static void verifySignature(Bytes data, Bytes signature) {
    require(signature.size() == 64, "Invalid signature length");
    auto hash = digest(data);
    BCRYPT_KEY_HANDLE key{};
    require(BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPUBLIC_BLOB,
                                &key, publisher, sizeof(publisher), 0) == 0, "Invalid publisher");
    auto status = BCryptVerifySignature(key, nullptr, hash.data(), ULONG(hash.size()),
        const_cast<PUCHAR>(signature.data()), 64, 0);
    BCryptDestroyKey(key);
    require(status == 0, "Invalid publisher signature");
}

// The public installer: a launcher, two programs and then a package with every feature.
struct Publisher { Bytes ui, helper, payload; };

static Publisher splitPublisher(Bytes file) {
    constexpr size_t footer = 3 * sizeof(ULONG) + 64;
    require(file.size() > footer, "Incomplete publisher");
    auto lengths = file.last(footer);
    file = file.first(file.size() - footer);
    require(!take(file, read<ULONG>(lengths)).empty(), "Missing publisher launcher");
    auto ui = take(file, read<ULONG>(lengths));
    auto helper = take(file, read<ULONG>(lengths));
    require(!ui.empty() && !helper.empty() && (selectionOf(file) & publisherFlag), "Invalid publisher payload");
    return {ui, helper, file};
}

#ifdef CHUBBY_PUBLISHER
// Its prefix and lengths are signed together with the complete payload.
static Publisher openPublisher(Bytes file) {
    require(file.size() > 64, "Incomplete publisher");
    verifySignature(file.first(file.size() - 64), file.last(64));
    return splitPublisher(file);
}
#endif

// The signed list of a release. Nothing but the list has been checked when this returns.
static Package readList(Bytes file, ULONG expected) {
    constexpr size_t tailSize = sizeof(Trailer) + sizeof(ULONG);
    require(file.size() >= tailSize && selectionOf(file) == expected, "Unexpected selection");
    auto tail = file.last(tailSize);
    const auto trailer = read<Trailer>(tail);
    file = file.first(file.size() - tailSize);
    require(trailer.inventorySize <= 16 * 1024 * 1024 && trailer.inventorySize + 64 <= file.size() &&
            trailer.invitationSize <= maxInvitation, "Invalid inventory or invitation size");
    Package result{};
    result.signedInventory = file.last(trailer.inventorySize + 64);
    file = file.first(file.size() - result.signedInventory.size());
    auto inventory = result.signedInventory.first(trailer.inventorySize);
    verifySignature(inventory, result.signedInventory.last(64));
    require(read<ULONG>(inventory) == format, "Unknown format");
    result.release = read<ULONG>(inventory);
    result.built = read<ULONGLONG>(inventory);
    const auto count = read<ULONG>(inventory);
    require(result.release && count >= 2 && count <= 65536, "Invalid release or inventory");
    std::set<std::string> names{"HOUSEHOLD.BIN"};
    ULONG offered = 0;
    for (ULONG i = 0; i < count; ++i) {
        Entry entry{};
        entry.features = read<ULONG>(inventory);
        entry.size = read<ULONG>(inventory);
        entry.hash = read<Hash>(inventory);
        const auto path = take(inventory, read<USHORT>(inventory));
        entry.name.assign(path.begin(), path.end());
        auto upper = entry.name;
        for (auto &c : upper) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        require(safeName(upper) && names.insert(upper).second, "Invalid or duplicate file name");
        // This program comes first. Optional files keep to their own folder, so the base can't depend on them unnoticed.
        require(i ? upper != "RUNNER.EXE" : entry.name == "Runner.exe" && entry.size && !entry.features, "Invalid runner");
        require(!(entry.features & publisherFlag) && !entry.features == !upper.starts_with("FEATURES/"), "Invalid feature file");
        offered |= entry.features;
        result.list.push_back(std::move(entry));
    }
    // A newer version may bring features this one has never heard of.
    require(!(expected & ~publisherFlag & ~offered), "Missing feature file");
    if (names.contains("CHUBBYSERVICE.EXE"))
        require(result.release == chubby::release, "The household runtime and publisher release differ");
    for (const auto &name : names)
        for (auto slash = name.find('/'); slash != name.npos; slash = name.find('/', slash + 1))
            require(!names.contains(name.substr(0, slash)), "File shadows a directory");
    require(inventory.empty() && trailer.invitationSize <= file.size(), "Invalid household payload");
    // This checksum detects corruption. The native core must authenticate the
    // household, release and selection before installation.
    result.invitation = file.last(trailer.invitationSize);
    require((!(expected & publisherFlag) || result.invitation.empty()) && digest(result.invitation) == trailer.invitationHash,
            "Invalid household payload");
    result.content = file.first(file.size() - trailer.invitationSize);
    return result;
}

// Opens an installed file. It must be a plain file on a path without links.
static const Mapping &openInstalled(Package &package, const fs::path &root, const Entry &entry) {
    fs::path source = root;
    for (const auto &component : fs::path(entry.name)) {
        source /= component;
        require(!(GetFileAttributesW(source.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT), "Missing or linked component");
    }
    return package.installedFiles.emplace_back(source, entry.size);
}

// Checks every file of a selection, which can be smaller than what is there. A public installer carries all files.
static Package verify(Bytes file, ULONG expected, const fs::path &installed = {}, ULONG selection = MAXDWORD) {
    auto result = readList(file, expected);
    const bool publishing = expected & publisherFlag;
    if (selection == MAXDWORD) selection = expected & ~publisherFlag;
    require((selection & expected) == selection, "Missing requested feature");
    const auto root = installed.empty() ? installed : resourceRoot(installed);
    for (const auto &entry : result.list) {
        const bool wanted = entry.wanted(selection), packed = installed.empty() || &entry == &result.list.front();
        if (!wanted && (!packed || (!publishing && !entry.wanted(expected)))) continue;
        const auto data = packed ? take(result.content, entry.size) : openInstalled(result, root, entry).data;
        require(data.size() == entry.size && digest(data) == entry.hash, "Incorrect component");
        if (wanted) result.files.push_back({entry.name, data});
    }
    require(result.content.empty(), "Invalid household payload");
    return result;
}

static void create(const fs::path &path, const std::vector<Bytes> &blocks) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(file != INVALID_HANDLE_VALUE, "Cannot create new file");
    bool ok = true;
    for (auto block : blocks) {
        DWORD written{};
        if (!block.empty() && (!WriteFile(file, block.data(), DWORD(block.size()), &written, nullptr)
                              || written != block.size())) {
            ok = false;
            break;
        }
    }
    if (!CloseHandle(file) || !ok) {
        DeleteFileW(path.c_str());
        throw std::runtime_error("Write failed");
    }
}

static void pack(const Package &package, std::vector<Bytes> blocks, const fs::path &path, ULONG mask, Bytes invitation) {
    Trailer trailer{ULONG(package.signedInventory.size() - 64), ULONG(invitation.size()), digest(invitation)};
    blocks.insert(blocks.end(), {invitation, package.signedInventory,
        Bytes(reinterpret_cast<const UCHAR *>(&trailer), sizeof(trailer)),
        Bytes(reinterpret_cast<const UCHAR *>(&mask), sizeof(mask))});
    create(path, blocks);
}

static void prepare(const Package &package, const fs::path &path, ULONG mask, Bytes invitation) {
    std::vector<Bytes> blocks;
    for (const auto &part : package.files) blocks.push_back(part.data);
    pack(package, std::move(blocks), path, mask, invitation);
}

static void extract(const Package &package, const fs::path &root, bool setup) {
    constexpr std::string_view required[] = {
        "client/ChubbyLight.exe", "ChubbyService.exe", "libcrypto-3-x64.dll", "libssl-3-x64.dll", "vcruntime140.dll", "features.json"
    };
    if (setup) {
        for (auto name : required) {
            auto part = std::ranges::find(package.files, name, &File::name);
            require(part != package.files.end() && !part->data.empty(), "Missing setup component");
        }
    }
    const auto resources = resourceRoot(root);
    for (size_t i = 1; i < package.files.size(); ++i) {
        auto &part = package.files[i];
        if (setup && !part.name.starts_with("client/") && std::ranges::find(required, part.name) == std::end(required))
            continue;
#ifdef CHUBBY_PUBLISHER
        if (part.name == "client/ChubbyLight.exe" || part.name == "ChubbyService.exe") continue;
#endif
        fs::path dest = resources;
        fs::path relative(part.name);
        for (const auto &dir : relative.parent_path()) {
            dest /= dir;
            if (!CreateDirectoryW(dest.c_str(), nullptr)) {
                auto attr = GetFileAttributesW(dest.c_str());
                require((attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY,
                        "Invalid directory");
            }
        }
        create(dest / relative.filename(), {part.data});
    }
    if (!package.invitation.empty()) create(root / L"household.bin", {package.invitation});
}

struct SetupDirectory {
    fs::path root, cleanup;
    explicit SetupDirectory(const fs::path &parent = fs::temp_directory_path()) {
        ULONGLONG id[2]{};
        require(BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(id), sizeof(id), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0,
                "Cannot create a temporary folder name");
        root = fs::absolute(parent) /
               (L"ChubbyLight-" + std::to_wstring(id[0]) + L"-" + std::to_wstring(id[1]));
        cleanup = resourceRoot(root);
        // An elevated install can make Administrators the owner. Explorer runs as the user.
        alignas(TOKEN_USER) BYTE token[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        DWORD size{};
        require(GetTokenInformation(GetCurrentProcessToken(), TokenUser, token, sizeof(token), &size),
                "Cannot identify the installing user");
        LPWSTR sid{};
        require(ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(token)->User.Sid, &sid),
                "Cannot read the installing user's SID");
        const auto permissions = std::wstring(L"D:P(A;OICI;FA;;;") + sid + L")";
        LocalFree(sid);
        PSECURITY_DESCRIPTOR descriptor{};
        require(ConvertStringSecurityDescriptorToSecurityDescriptorW(
                    permissions.c_str(), SDDL_REVISION_1, &descriptor, nullptr), "Cannot set folder permissions");
        SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
        bool created = CreateDirectoryW(root.c_str(), &security) != FALSE;
        LocalFree(descriptor);
        require(created, "Cannot create a private temporary folder");
    }
    ~SetupDirectory() {
        std::error_code error;
        for (int attempt = 0; attempt < 5; ++attempt) {
            fs::remove_all(cleanup, error);
            if (!error) return;
            Sleep(100);
        }
        MessageBoxW(nullptr, root.c_str(), L"ChubbyLight could not remove this private setup folder", MB_ICONWARNING);
    }
};

#ifdef CHUBBY_PUBLISHER
static void extractSetup(const Publisher &builder, const fs::path &root) {
    extract(verify(builder.payload, selectionOf(builder.payload)), root, true);
    create(root / L"client/PrepareUI.exe", {builder.ui});
    create(root / L"PrepareHive.exe", {builder.helper});
}
#endif

static void setup(const fs::path &self) {
    Opening sign;
    Mapping input(self);
    SetupDirectory temp;
    auto dir = temp.root / L"client";
#ifdef CHUBBY_PUBLISHER
    auto builder = openPublisher(input.data);
    extractSetup(builder, temp.root);
    auto exe = dir / L"PrepareUI.exe";
    auto args = L"\"" + exe.wstring() + L"\" \"" + self.wstring() + L"\"";
#else
    const auto selection = selectionOf(input.data);
    auto package = verify(input.data, selection);
    extract(package, temp.root, true);
    auto exe = dir / L"ChubbyLight.exe";
    auto args = L"\"" + exe.wstring() + L"\" --setup \"" + self.wstring() + L"\" " + std::to_wstring(selection);
#endif
    STARTUPINFOW start{sizeof(start)};
    PROCESS_INFORMATION child{};
    require(CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                           dir.c_str(), &start, &child), "Cannot start ChubbyLight setup");
    CloseHandle(child.hThread);
    sign.until(child.hProcess);
    DWORD code{};
    bool finished = WaitForSingleObject(child.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hProcess);
    require(finished && !code, "ChubbyLight setup closed unexpectedly");
}

static std::string nameOf(const Package &package) {
    std::string name;
    char digits[3];
    for (const auto byte : digest(package.signedInventory.first(package.signedInventory.size() - 64))) {
        std::snprintf(digits, sizeof(digits), "%02X", byte);
        name += digits;
    }
    return name;
}

// Which version this is: the hash of its list, the selection and when it was built. Two PCs with the same first two have the same files.
// Every feature that this version has, installed or not.
static ULONG offered(const Package &package) {
    ULONG all = 0;
    for (const auto &entry : package.list) all |= entry.features;
    return all;
}

static void describe(const Package &package, ULONG selection) {
    std::printf("=%s %lu %llu\n", nameOf(package).c_str(), selection, package.built);
}

#ifndef CHUBBY_PUBLISHER
// Something that files of a version can come from: this program with what it carries or what is installed around it, a package, or the public
// installer. Only its list has been checked, so each file still has to be. A download can lack whatever nobody asked for.
struct Source {
    Mapping file;
    Package package;
    ULONG selection;
    std::vector<std::optional<Bytes>> parts;  // In the order of the list.
    fs::path folder;

    explicit Source(const fs::path &path) : file(path) {
        auto data = file.data;
        try { package = readList(data, selectionOf(data)); }
        catch (const std::exception &) {
            data = splitPublisher(data).payload;
            package = readList(data, selectionOf(data));
        }
        selection = selectionOf(data);
        auto content = package.content;
        // An installed program keeps just the list. Its files lie beside it.
        const bool installed = content.size() == package.list.front().size;
        if (installed) folder = resourceRoot(fs::absolute(path).parent_path());
        for (const auto &entry : package.list) {
            const bool here = (selection & publisherFlag) || entry.wanted(selection);
            parts.push_back(here && (!installed || parts.empty()) ? std::optional(take(content, entry.size)) : std::nullopt);
        }
        require(content.empty(), "Invalid household payload");
        selection &= ~publisherFlag;
    }
    bool same(const Source &other) const { return std::ranges::equal(package.signedInventory, other.package.signedInventory); }
    // Nothing if it isn't there or isn't what the list says.
    std::optional<Bytes> find(size_t index) {
        const auto &entry = package.list[index];
        auto data = parts[index];
        if (!data && !folder.empty() && entry.wanted(selection)) try { data = openInstalled(package, folder, entry).data; }
        catch (const std::exception &) { return {}; }
        return data && data->size() == entry.size && digest(*data) == entry.hash ? data : std::nullopt;
    }
};

// For a download: which version the file is, and where in it the missing features lie. Another version than this one has to bring its base and all of them.
static int showRanges(const fs::path &self, ULONG missing, ULONG all, const fs::path &file) {
    const Source own(self), other(file);
    describe(other.package, other.selection);
    const bool same = own.same(other);
    for (size_t i = 0; i < other.parts.size(); ++i) {
        const auto &entry = other.package.list[i];
        if (other.parts[i] && (entry.features ? (entry.features & (same ? missing : all)) != 0 : !same))
            std::printf("%zu %lu\n", size_t(other.parts[i]->data() - other.file.data.data()), entry.size);
    }
    return 0;
}

// Puts one version with exactly these features into a file, without an invitation. Each part can come from any of the sources. Whoever wants a certain
// version names it. "any" means this one, then the newest one that is complete, and never one from before this one. Otherwise it tells which features
// are missing.
static int assemble(const fs::path &self, ULONG mask, std::wstring_view wanted, const fs::path &output, std::span<wchar_t *> files) {
    std::deque<Source> sources;
    sources.emplace_back(self);
    for (const auto *file : files) try { sources.emplace_back(file); }
    catch (const std::exception &) { /* It isn't from us, or too much of it is missing. */ }
    std::vector<Source *> versions;
    for (auto &source : sources) {
        if (wanted != L"any") {
            const auto name = nameOf(source.package);
            if (!std::ranges::equal(wanted, name)) continue;
        } else if (source.package.built < sources.front().package.built) continue;
        versions.push_back(&source);
    }
    std::ranges::stable_sort(versions, [&](auto a, auto b) {
        return a == &sources.front() || (b != &sources.front() && a->package.built > b->package.built);
    });
    ULONG missing = versions.empty() ? mask | publisherFlag : 0;
    for (const auto version : versions) {
        const auto &list = version->package.list;
        std::vector<Bytes> blocks;
        ULONG lacks = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            if (!list[i].wanted(mask)) continue;
            std::optional<Bytes> data;
            for (auto &source : sources) if (!data && source.same(*version)) data = source.find(i);
            if (data) blocks.push_back(*data);
            else lacks |= list[i].features ? list[i].features & mask : publisherFlag;
        }
        lacks |= mask & ~offered(version->package);
        if (version == versions.front()) missing = lacks;
        if (lacks) continue;
        pack(version->package, blocks, output, mask, {});
        describe(version->package, mask);
        return 0;
    }
    std::printf("-%lu\n", missing);
    return 4;
}

// For the service of the installed program: which version it is, which features there are, and one line for each file of those it has, "+" if it may
// be used. Nothing else is read.
static int checkFeatures(const fs::path &self) {
    Mapping input(self);
    const auto selection = selectionOf(input.data);
    auto package = readList(input.data, selection);
    describe(package, selection);
    std::printf("~%lu\n", offered(package));
    for (const auto &entry : package.list) {
        if (!entry.features || !entry.wanted(selection)) continue;
        bool good = false;
        try { good = digest(openInstalled(package, resourceRoot(self.parent_path()), entry).data) == entry.hash; }
        catch (const std::exception &) { /* Missing, linked or of another size. */ }
        std::printf("%c%s\n", good ? '+' : '-', entry.name.c_str());
    }
    return 0;
}
#endif

#ifndef CHUBBY_PUBLISHER
// Administrator rights only go to the program in the protected folder. A temporary copy could be swapped by any program.
static int uninstall(const fs::path &self, const std::wstring &selection, const std::wstring &name) {
    if (MessageBoxW(nullptr, L"Remove ChubbyLight from this PC?\n\nIts place in your Hive and your settings stay on this PC, "
                    L"so you can install it again later.", L"ChubbyLight", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 0;
    // Windows can't remove a folder that a program still works in.
    wchar_t system[MAX_PATH];
    require(GetSystemDirectoryW(system, MAX_PATH) && SetCurrentDirectoryW(system), "Cannot leave the program folder");
    const LastOrders orders(self.parent_path());
    const int result = runElevated(self, L"--remove-system " + selection + L" " + name);
    if (result == 2) return 0;
    if (result) {
        MessageBoxW(nullptr, L"ChubbyLight couldn't be removed completely.\n\nClose programs that use its folder and remove it again. "
                    L"If that doesn't help, restart this PC first.", L"ChubbyLight", MB_OK | MB_ICONWARNING);
        return 1;
    }
    // An administrator's account may differ from this one. These entries belong to the user who asked.
    removeUserEntries(name);
    orders.carryOut();
    return 0;
}
#endif

static ULONG selectionFrom(std::wstring_view digits) {
    require(!digits.empty() && digits.size() <= 9 && digits.find_first_not_of(L"0123456789") == digits.npos &&
            (digits.size() == 1 || digits.front() != L'0'), "Invalid selection");
    return std::wcstoul(std::wstring(digits).c_str(), nullptr, 10);
}

#ifndef CHUBBY_PUBLISHER
// Another version or other features for this PC, in a file that any program of the user could have changed. So this program, which only administrators can
// change, checks it, copies it where only they can write and starts it from there. Meanwhile nobody can change either of them. It doesn't wait for the
// end, because it lies in the folder that is about to be replaced. Whoever asked sees what is installed afterwards.
static int admit(const fs::path &self, const std::wstring &selection, const std::wstring &name, const fs::path &file, std::wstring user) {
    if (user.empty()) user = currentUser();
    if (!elevated()) return runElevated(self, L"--admit " + selection + L" " + name + L" \"" + file.wstring() + L"\" " + user);
    const auto base = programFolder(name), program = base / L"ChubbyLight-update.exe";
    std::error_code error;
    require(fs::equivalent(self, base / L"current" / L"Runner.exe", error), "Only the installed program can do that");
    fs::remove(program, error);  // Not while it runs, as an update of the Hive.
    {
        const Mapping next(file);
        create(program, {next.data});
    }
    try {
        // Only what lies here is checked. Something could still change the other one.
        const Mapping mine(self), copy(program);
        const auto package = verify(copy.data, selectionFrom(selection));
        require(package.invitation.empty() && package.built >= readList(mine.data, selectionOf(mine.data)).built, "Not a newer version");
    } catch (const std::exception &) {
        fs::remove(program, error);
        throw;
    }
    wchar_t system[MAX_PATH];
    require(GetSystemDirectoryW(system, MAX_PATH), "Cannot leave the program folder");
    auto command = L"\"" + program.wstring() + L"\" --install-system " + selection + L" " + name + L" " + user;
    STARTUPINFOW start{sizeof(start)};
    PROCESS_INFORMATION child{};
    require(CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, system, &start, &child), "Cannot start the new version");
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return 0;
}

// Whether an installed version has the same list. Then only the features change.
static bool sameVersion(const Package &package, const fs::path &folder) try {
    const Mapping runner(folder / L"Runner.exe");
    return std::ranges::equal(readList(runner.data, selectionOf(runner.data)).signedInventory, package.signedInventory);
} catch (const std::exception &) { return false; }

// What was left out is gone, also from the version before. Going back then brings only what this PC still has.
static void trim(const fs::path &folder, ULONG selection) {
    std::error_code error;
    try {
        const auto path = folder / L"Runner.exe", next = folder / L"Runner.tmp";
        fs::remove(next, error);
        std::vector<Entry> list;
        ULONG mask = 0, kept = 0;
        bool always = false;
        {
            const Mapping runner(path);
            mask = selectionOf(runner.data);
            kept = mask & selection;
            const auto package = readList(runner.data, mask);
            always = !(offered(package) & chubby::roles);
            list = package.list;
            if (kept != mask) {
                std::vector<UCHAR> bytes(runner.data.begin(), runner.data.end());
                memcpy(bytes.data() + bytes.size() - sizeof(kept), &kept, sizeof(kept));
                create(next, {bytes});
            }
        }
        // One from before Host and Viewer could be left out always has both.
        if (always && (selection & chubby::roles) != chubby::roles) return void(fs::remove_all(folder, error));
        // First it says that it doesn't have them, then they go. Whatever happens in between, it still works.
        if (kept != mask) require(MoveFileExW(next.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING), "Cannot change the version before");
        for (const auto &entry : list) if (entry.features && !entry.wanted(kept)) fs::remove(folder / entry.name, error);
    } catch (const std::exception &) { /* It stays as it was, and the next change tries again. */ }
}
#endif

int wmain(int argc, wchar_t **argv) try {
    using namespace std::literals;
    wchar_t self[32768];
    auto length = GetModuleFileNameW(nullptr, self, DWORD(std::size(self)));
    require(length && length < std::size(self), "Cannot locate package");
    require(SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32), "Cannot restrict libraries");
    if (argc == 1) {
        setup(self);
        return 0;
    }
    const auto action = std::wstring_view(argv[1]);
#ifndef CHUBBY_PUBLISHER
    if (argc == 2 && action == L"--check-features"sv) return checkFeatures(self);
    if (argc == 5 && action == L"--ranges"sv) return showRanges(self, selectionFrom(argv[2]), selectionFrom(argv[3]), argv[4]);
    if (argc >= 5 && action == L"--assemble"sv) return assemble(self, selectionFrom(argv[2]), argv[3], argv[4], {argv + 5, size_t(argc - 5)});
    if ((argc == 5 || argc == 6) && action == L"--admit"sv) return admit(self, argv[2], argv[3], argv[4], argc == 6 ? argv[5] : L"");
#endif
    // A GUI executable has no console by default. Preserve redirected CLI streams.
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE *stream{};
        if (_fileno(stdout) < 0) freopen_s(&stream, "CONOUT$", "w", stdout);
        if (_fileno(stderr) < 0) freopen_s(&stream, "CONOUT$", "w", stderr);
    }
#ifdef CHUBBY_PUBLISHER
    if (argc == 3 && action == L"--verify-publisher"sv) {
        Mapping input(argv[2]);
        auto builder = openPublisher(input.data);
        verify(builder.payload, selectionOf(builder.payload));
        return 0;
    }
    if (argc == 3 && action == L"--extract-setup"sv) {
        Mapping input(self);
        auto builder = openPublisher(input.data);
        const auto destination = fs::absolute(argv[2]);
        SetupDirectory stage(destination.parent_path());
        auto output = stage.root / L"setup";
        require(CreateDirectoryW(output.c_str(), nullptr), "Cannot stage setup");
        extractSetup(builder, output);
        require(MoveFileW(output.c_str(), destination.c_str()), "Use a new setup folder");
        return 0;
    }
    require(((argc == 4 || argc == 5) && action == L"--prepare"sv) ||
            (argc == 4 && action == L"--verify"sv), "Unknown action or invalid arguments");
#else
    const bool install = action == L"--install"sv;
    const bool repack = action == L"--repack"sv;
    const bool forWindows = action == L"--install-system"sv;
    if (argc == 4 && action == L"--uninstall-system"sv) return uninstall(self, argv[2], argv[3]);
    if (argc == 4 && action == L"--remove-system"sv) {
        uninstallWindows(argv[3], self);
        return 0;
    }
    require((argc == 5 && (repack || forWindows)) || (argc == 4 && (repack || install || forWindows || action == L"--verify"sv || action == L"--extract"sv)),
            "Unknown action or invalid arguments");
#endif
    const ULONG mask = selectionFrom(argv[2]);
    fs::path path(argv[3]);
    Mapping input(action == L"--verify"sv ? path : fs::path(self));
    if (action == L"--verify"sv) {
        auto package = verify(input.data, mask);
        describe(package, mask);
        std::printf("~%lu\n", offered(package));
        return 0;
    }
#ifdef CHUBBY_PUBLISHER
    auto builder = openPublisher(input.data);
    auto package = verify(builder.payload, selectionOf(builder.payload), {}, mask);
    if (argc == 5) prepare(package, path, mask, Mapping(argv[4], maxInvitation).data);
    else prepare(package, path, mask, {});
#else
    auto package = repack ? verify(input.data, selectionOf(input.data), fs::path(self).parent_path(), mask) : verify(input.data, mask);
    auto unpack = [&](const fs::path &output) {
        extract(package, output, false);
        // Store just the signed runner, inventory and mask. Never cache a second payload or invitation.
        package.files.resize(1);
        prepare(package, output / L"Runner.exe", mask, {});
    };
    if (forWindows) {
        require(package.release == chubby::release, "Invalid install source");
        const std::wstring user = argc == 5 ? argv[4] : currentUser();
        if (!elevated()) return runElevated(self, std::wstring(L"--install-system ") + argv[2] + L" " + argv[3] + L" " + user);
        // Setup has already activated this PC with the invitation. It never belongs in a folder others can read.
        package.invitation = {};
        installWindows(argv[3], argv[2], user, {unpack, [&](const fs::path &folder) { return sameVersion(package, folder); },
                                                [&](const fs::path &folder) { trim(folder, mask); }});
    } else if (install || repack) {
        require(package.release == chubby::release && package.invitation.empty() == repack, "Invalid install source");
        SetupDirectory stage(fs::absolute(path).parent_path());
        auto output = stage.root / L"payload";
        if (install) {
            require(CreateDirectoryW(output.c_str(), nullptr), "Cannot stage installation");
            unpack(output);
        } else {
            // Without an invitation it only updates PCs that have ChubbyLight.
            if (argc == 5) prepare(package, output, mask, Mapping(argv[4], maxInvitation).data);
            else prepare(package, output, mask, {});
        }
        require(MoveFileW(output.c_str(), path.c_str()), "Cannot publish to the new destination");
    } else {
        require(CreateDirectoryW(path.c_str(), nullptr), "Use a new extraction folder");
        extract(package, path, false);
    }
#endif
    return 0;
#ifndef CHUBBY_PUBLISHER
} catch (const PutBack &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 3;
#endif
} catch (const std::exception &error) {
    if (argc == 1) MessageBoxA(nullptr, error.what(), "ChubbyLight setup failed", MB_OK | MB_ICONERROR);
    else std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
