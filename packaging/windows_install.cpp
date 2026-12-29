#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "windows_install.h"
#include <aclapi.h>
#include <netfw.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

static void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

struct CloseServiceLater { void operator()(SC_HANDLE h) const { CloseServiceHandle(h); } };
using ServiceHandle = std::unique_ptr<SC_HANDLE__, CloseServiceLater>;
struct FreeLater { void operator()(void *p) const { LocalFree(p); } };
struct FreeText { void operator()(OLECHAR *p) const { SysFreeString(p); } };
using Text = std::unique_ptr<OLECHAR, FreeText>;
static Text text(const std::wstring &value) { return Text(SysAllocString(value.c_str())); }

static fs::path folder(REFKNOWNFOLDERID id) {
    PWSTR path{};
    require(SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)), "Cannot find a Windows folder");
    fs::path result(path);
    CoTaskMemFree(path);
    return result;
}

fs::path programFolder(const std::wstring &name) {
    require(!name.empty() && name.size() <= 40 && name.starts_with(L"ChubbyLight") &&
            name.find_first_of(L"\\/:. \"") == name.npos, "Invalid installation name");
    return folder(FOLDERID_ProgramFiles) / name;
}

constexpr auto identity = L"device";
// Everything that may listen to the network. Only a PC that hosts has the second one.
constexpr auto hostFolder = L"features\\Host";

static std::unique_ptr<void, FreeLater> security(const wchar_t *rules) {
    PSECURITY_DESCRIPTOR descriptor{};
    require(ConvertStringSecurityDescriptorToSecurityDescriptorW(rules, SDDL_REVISION_1, &descriptor, nullptr),
            "Cannot create access rules");
    return std::unique_ptr<void, FreeLater>(descriptor);
}

static void createProtected(const fs::path &path, const wchar_t *rules) {
    const auto descriptor = security(rules);
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor.get(), FALSE};
    if (CreateDirectoryW(path.c_str(), &attributes)) return;
    const auto found = GetFileAttributesW(path.c_str());
    BOOL present{}, defaulted{};
    PACL list{};
    // Program Files belongs to administrators. An existing folder can only come from one of them.
    require((found & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY &&
            GetSecurityDescriptorDacl(descriptor.get(), &present, &list, &defaulted) &&
            SetNamedSecurityInfoW(const_cast<PWSTR>(path.c_str()), SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  nullptr, nullptr, list, nullptr) == ERROR_SUCCESS, "Cannot protect the program folder");
}

static void removeFolder(const fs::path &path) {
    std::error_code error;
    for (int attempt = 0; attempt < 20; ++attempt) {
        fs::remove_all(path, error);
        if (!error) return;
        Sleep(250);
    }
    throw std::runtime_error("Cannot remove an old program folder. Close ChubbyLight first.");
}

static void stopService(SC_HANDLE service) {
    SERVICE_STATUS status{};
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    for (int i = 0; i < 300 && QueryServiceStatus(service, &status) && status.dwCurrentState != SERVICE_STOPPED; ++i) Sleep(100);
    require(status.dwCurrentState == SERVICE_STOPPED, "The ChubbyLight service did not stop");
}

static void registerService(const std::wstring &name, const fs::path &current) {
    ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE));
    require(manager != nullptr, "Cannot open Windows services");
    const auto command = L"\"" + (current / L"ChubbyService.exe").wstring() + L"\" service " + name;
    ServiceHandle service(OpenServiceW(manager.get(), name.c_str(), SERVICE_ALL_ACCESS));
    if (!service) {
        service.reset(CreateServiceW(manager.get(), name.c_str(), name.c_str(), SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                                     SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr));
        require(service != nullptr, "Cannot create the ChubbyLight service");
    } else {
        // Whether it starts with Windows stays as the user chose it in the launcher.
        require(ChangeServiceConfigW(service.get(), SERVICE_WIN32_OWN_PROCESS, SERVICE_NO_CHANGE, SERVICE_ERROR_NORMAL,
                                     command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, name.c_str()), "Cannot update the ChubbyLight service");
    }
    wchar_t info[] = L"Shares this PC's screen with your other PCs, including administrator windows and the lock screen.";
    SERVICE_DESCRIPTIONW description{info};
    ChangeServiceConfig2W(service.get(), SERVICE_CONFIG_DESCRIPTION, &description);
    // Windows' defaults, plus the right to start it for whoever is signed in. The launcher does that.
    const auto access = security(L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWRPLOCRRC;;;IU)(A;;CCLCSWLOCRRC;;;SU)");
    require(SetServiceObjectSecurity(service.get(), DACL_SECURITY_INFORMATION, access.get()), "Cannot set access to the service");
}

// The same plain rules as Sunshine's, but only for PCs in the same network. Which of these networks may call is decided in
// core/network.cpp, because Windows has no mark for this PC's own hotspot that a rule could ask for.
static void firewall(const std::wstring &name, const fs::path &current) {
    ComPtr<INetFwPolicy2> policy;
    ComPtr<INetFwRules> rules;
    require(SUCCEEDED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&policy))) &&
            SUCCEEDED(policy->get_Rules(&rules)), "Cannot open the Windows firewall");
    // Until version 1.0 every PC was a host, and going back to one of those needs its rule again.
    const auto host = fs::exists(current / L"host") ? fs::path(L"host") : fs::path(hostFolder);
    for (const auto &[part, program] : {std::pair{L"Service", fs::path(L"ChubbyService.exe")}, std::pair{L"Host", host / L"ChubbyHost.exe"}})
        for (const auto &[label, protocol] : {std::pair{L"TCP", NET_FW_IP_PROTOCOL_TCP}, std::pair{L"UDP", NET_FW_IP_PROTOCOL_UDP}}) {
            const auto title = text(name + L" " + part + L" (" + label + L")");
            for (int i = 0; i < 8; ++i) {
                ComPtr<INetFwRule> old;
                if (FAILED(rules->Item(title.get(), &old)) || FAILED(rules->Remove(title.get()))) break;
            }
            if (current.empty() || !fs::exists(current / program)) continue;
            ComPtr<INetFwRule> rule;
            require(SUCCEEDED(CoCreateInstance(__uuidof(NetFwRule), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&rule))) &&
                    SUCCEEDED(rule->put_Name(title.get())) && SUCCEEDED(rule->put_Grouping(text(name).get())) &&
                    SUCCEEDED(rule->put_ApplicationName(text((current / program).wstring()).get())) &&
                    SUCCEEDED(rule->put_Protocol(protocol)) && SUCCEEDED(rule->put_Direction(NET_FW_RULE_DIR_IN)) &&
                    SUCCEEDED(rule->put_RemoteAddresses(text(L"LocalSubnet").get())) &&
                    SUCCEEDED(rule->put_Profiles(NET_FW_PROFILE2_ALL)) && SUCCEEDED(rule->put_Action(NET_FW_ACTION_ALLOW)) &&
                    SUCCEEDED(rule->put_Enabled(VARIANT_TRUE)) && SUCCEEDED(rules->Add(rule.Get())), "Cannot add a firewall rule");
        }
}

static std::wstring appKey(const std::wstring &name) { return L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" + name; }

// What Windows' app list says about the installed features.
static std::wstring listedSelection(const std::wstring &name) {
    wchar_t text[2048]{};
    DWORD size = sizeof(text) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, appKey(name).c_str(), L"UninstallString", RRF_RT_REG_SZ, nullptr, text, &size)) return {};
    constexpr std::wstring_view order = L"--uninstall-system ";
    std::wstring_view found = text;
    const auto start = found.find(order);
    if (start == found.npos) return {};
    found.remove_prefix(start + order.size());
    return std::wstring(found.substr(0, found.find(L' ')));
}

static void listApp(const std::wstring &name, const std::wstring &selection, const fs::path &current) {
    auto set = [&](const wchar_t *value, const std::wstring &data) {
        require(RegSetKeyValueW(HKEY_LOCAL_MACHINE, appKey(name).c_str(), value, REG_SZ, data.c_str(),
                                DWORD((data.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS, "Cannot add ChubbyLight to the app list");
    };
    set(L"DisplayName", name);
    set(L"DisplayIcon", (current / L"client" / L"ChubbyLight.exe").wstring());
    set(L"InstallLocation", current.wstring());
    set(L"UninstallString", L"\"" + (current / L"Runner.exe").wstring() + L"\" --uninstall-system " + selection + L" " + name);
    const DWORD yes = 1;
    for (const auto value : {L"NoModify", L"NoRepair"})
        RegSetKeyValueW(HKEY_LOCAL_MACHINE, appKey(name).c_str(), value, REG_DWORD, &yes, sizeof(yes));
}

bool elevated() {
    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    return GetTokenInformation(GetCurrentProcessToken(), TokenElevation, &elevation, size, &size) && elevation.TokenIsElevated;
}

int runElevated(const fs::path &program, const std::wstring &arguments) {
    SHELLEXECUTEINFOW start{sizeof(start)};
    start.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    start.lpVerb = L"runas";
    start.lpFile = program.c_str();
    start.lpParameters = arguments.c_str();
    start.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&start) || !start.hProcess) return GetLastError() == ERROR_CANCELLED ? 2 : 1;
    DWORD code = 0;
    if (WaitForSingleObject(start.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(start.hProcess, &code)) code = 1;
    CloseHandle(start.hProcess);
    return int(code);
}

struct Com {
    Com() { require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "Cannot start COM"); }
    ~Com() { CoUninitialize(); }
};

std::wstring currentUser() {
    alignas(TOKEN_USER) unsigned char data[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(data);
    LPWSTR id{};
    require(GetTokenInformation(GetCurrentProcessToken(), TokenUser, data, size, &size) &&
            ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(data)->User.Sid, &id), "Cannot identify the Windows user");
    const std::unique_ptr<void, FreeLater> release(id);
    return id;
}

// Programs on this PC may use a feature's program for days, as an agent does. Windows can't move a folder with a running
// program, but it can move the program out of it. So it keeps running, and a copy takes its place. The next update
// deletes what is left of it.
static void setAside(const fs::path &features, const fs::path &base) {
    std::error_code error;
    for (const auto &item : fs::directory_iterator(base, error))
        if (item.path().filename().wstring().starts_with(L"aside-")) DeleteFileW(item.path().c_str());
    for (const auto &item : fs::directory_iterator(features, error)) {
        if (!item.is_regular_file()) continue;  // The programs in a folder of a feature end with the service.
        const auto &file = item.path();
        const HANDLE idle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (idle != INVALID_HANDLE_VALUE) {
            CloseHandle(idle);
            continue;
        }
        const auto aside = base / (L"aside-" + std::to_wstring(GetTickCount64()) + L"-" + file.filename().wstring());
        if (!MoveFileW(file.c_str(), aside.c_str())) continue;
        if (!CopyFileW(aside.c_str(), file.c_str(), TRUE)) MoveFileW(aside.c_str(), file.c_str());
        else MoveFileExW(aside.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
}

// Ends every program of a folder, except in one part of it. A feature may still be putting something back. The host has nothing to put back.
static void endPrograms(const fs::path &folder, const fs::path &spared) {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry{sizeof(entry)};
    const auto prefix = folder.wstring() + L"\\";
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID);
        wchar_t path[32768];
        DWORD size = DWORD(std::size(path));
        if (process && QueryFullProcessImageNameW(process, 0, path, &size) && !_wcsnicmp(path, prefix.c_str(), prefix.size()) &&
            (_wcsnicmp(path, spared.c_str(), spared.native().size()) || std::wstring_view(path).ends_with(L"\\ChubbyHost.exe"))) {
            const bool feature = std::wstring_view(path).find(L"\\features\\") != std::wstring_view::npos;
            if (WaitForSingleObject(process, feature ? 15000 : 0) != WAIT_OBJECT_0) {
                TerminateProcess(process, 0);
                WaitForSingleObject(process, 5000);
            }
        }
        if (process) CloseHandle(process);
    }
    CloseHandle(snapshot);
}

// Whether the service that was just installed gets as far as listening to the launcher, and stays there for a moment.
static bool works(const std::wstring &name) {
    ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    ServiceHandle service(manager ? OpenServiceW(manager.get(), name.c_str(), SERVICE_QUERY_STATUS | SERVICE_START) : nullptr);
    if (!service || !StartServiceW(service.get(), 0, nullptr)) return false;
    const auto pipe = LR"(\\.\pipe\ProtectedPrefix\Administrators\ChubbyLight.Control.)" + name;
    int good = 0;
    for (int quarter = 0; quarter < 240 && good < 16; ++quarter, Sleep(250)) {
        SERVICE_STATUS status{};
        if (!QueryServiceStatus(service.get(), &status) || status.dwCurrentState == SERVICE_STOPPED) return false;
        const bool there = WaitNamedPipeW(pipe.c_str(), 1) || GetLastError() == ERROR_SEM_TIMEOUT;
        good = there ? good + 1 : 0;
    }
    return good == 16;
}

void installWindows(const std::wstring &name, const std::wstring &selection, const std::wstring &user, const NewVersion &version) {
    PSID valid{};
    require(ConvertStringSidToSidW(user.c_str(), &valid), "Cannot identify the Windows user");
    LocalFree(valid);
    const Com com;
    const auto base = programFolder(name), current = base / L"current", next = base / L"next", previous = base / L"previous";
    // With other features of the same version there is still the version before to go back to. What is replaced only stays until the new one works.
    // If the power failed in between, it is the last one that did.
    const auto aside = base / L"replaced", mark = base / identity / L"settle";
    // The same if "current" never got as far as its first start, see "settle" in service/main.cpp.
    const auto proven = fs::exists(aside) ? aside : fs::exists(mark) && fs::exists(previous) ? previous : current;
    const bool same = version.same(proven);
    const auto replaced = same ? aside : previous;
    createProtected(base, L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;GRGX;;;BU)");
    const auto rest = base / L"rest";
    removeFolder(rest);
    removeFolder(next);
    require(CreateDirectoryW(next.c_str(), nullptr), "Cannot create the program folder");
    version.unpack(next);
    // The host writes its private key and logs here. Nobody else on this PC may read them.
    constexpr auto closed = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    if (fs::exists(next / hostFolder)) createProtected(next / hostFolder / L"config", closed);
    const auto back = [&] {
        std::string how;
        std::ifstream(mark) >> how;
        return fs::exists(mark) && how != "new";
    };
    // The identity of this PC. It stays across updates.
    createProtected(base / identity, closed);
    // Whoever installs it on a PC without one also brings that identity. Another user could be at the screen first.
    if (const auto owner = base / identity / L"owner"; !fs::exists(base / identity / L"profile.bin") || !fs::exists(owner))
        require(bool(std::wofstream(owner) << user << std::flush), "Cannot set the owner of this PC");

    // Other PCs may be counting on this one. Whatever comes of this, the service runs again afterwards if it did before.
    ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    struct Resume {
        ServiceHandle service;
        bool ran = false;
        ~Resume() { if (ran) StartServiceW(service.get(), 0, nullptr); }
    } resume{ServiceHandle(manager ? OpenServiceW(manager.get(), name.c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_START) : nullptr)};
    if (resume.service) {
        SERVICE_STATUS status{};
        resume.ran = QueryServiceStatus(resume.service.get(), &status) && status.dwCurrentState == SERVICE_RUNNING;
        stopService(resume.service.get());
    }
    auto move = [](const fs::path &from, const fs::path &to) {
        // A program that just ended can hold its folder a moment longer.
        for (int attempt = 0; attempt < 40; ++attempt, Sleep(250))
            if (MoveFileW(from.c_str(), to.c_str())) return true;
        return false;
    };
    const auto before = listedSelection(name);
    // Power may have failed after moving the working version aside.
    const bool update = fs::exists(proven) || fs::exists(previous);
    if (fs::exists(current)) {
        setAside(current / L"features", base);
        endPrograms(current, current / L"features");
    }
    if (proven != current) {
        // Nobody knows whether what took its place works.
        removeFolder(current);
        require(move(proven, current), "Cannot put the last working version back");
    }
    if (fs::exists(current)) {
        removeFolder(replaced);
        require(move(current, replaced), "Close ChubbyLight first, then try again.");
    }
    try {
        // The service only starts for the first time once it has fitted the permissions to the features that are here now. "back" means that ChubbyLight was
        // removed from this PC before. That stays until the service has seen it, however often someone installs until then.
        if (fs::exists(base / identity / L"profile.bin") && !back())
            require(bool(std::ofstream(mark) << (update ? "new" : "back") << std::flush), "Cannot reset the permissions of this PC");
        require(move(next, current), "Cannot publish the program folder");
        registerService(name, current);
        firewall(name, current);
        listApp(name, selection, current);
        // Before it belongs to a Hive, the service has nothing to do.
        if (update && fs::exists(base / identity / L"profile.bin") && !works(name)) throw PutBack("This version doesn't start on this PC.");
    } catch (const std::exception &) {
        // The service refers to the same paths, so the previous version works again as it was.
        if (update && fs::exists(current)) {
            try { if (resume.service) stopService(resume.service.get()); }
            catch (const std::exception &) { /* It hangs. The next line ends it. */ }
            endPrograms(current, current / L"features");
            setAside(current / L"features", base);
        }
        if (update) {
            require((!fs::exists(current) || move(current, next)) && move(replaced, current), "Cannot restore the previous version");
            std::error_code error;
            if (!back()) fs::remove(mark, error);  // It knows its own features already.
            // It can have other features than the one that failed.
            firewall(name, current);
            if (!before.empty()) listApp(name, before, current);
        }
        throw;
    }
    // Nothing of a feature that was left out stays.
    std::error_code error;
    // Under another name first. Half of it must never pass for the last selection that worked.
    if (same && move(replaced, rest)) fs::remove_all(rest, error);
    if (fs::exists(previous)) version.trim(previous);
}

// Everything but the identity of this PC, which would otherwise be a stranger to its Hive after a new installation.
static void removePrograms(const fs::path &base) {
    for (const auto &item : fs::directory_iterator(base))
        if (_wcsicmp(item.path().filename().c_str(), identity)) removeFolder(item.path());
    fs::remove(base / identity / L"owner");  // Whoever installs it again controls it.
    for (const auto file : {L"activity.log", L"activity.log.old"}) fs::remove(base / identity / file);
}

void uninstallWindows(const std::wstring &name, const fs::path &self) {
    const Com com;
    const auto base = programFolder(name);
    std::error_code error;
    require(elevated() && fs::equivalent(self, base / L"current" / L"Runner.exe", error), "Remove ChubbyLight from Windows' app list");
    require(SetCurrentDirectoryW(folder(FOLDERID_System).c_str()), "Cannot leave the program folder");
    ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    require(manager != nullptr, "Cannot open Windows services");
    // Stop the service first. It restores changed screens before it ends.
    if (ServiceHandle service(OpenServiceW(manager.get(), name.c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE)); service) {
        stopService(service.get());
        require(DeleteService(service.get()) || GetLastError() == ERROR_SERVICE_MARKED_FOR_DELETE, "Cannot remove the ChubbyLight service");
    }
    endPrograms(base, self);  // This program and the one that waits for it.
    firewall(name, {});
    // Windows can't delete a running program, but it can move it out of the folder. The next restart deletes it.
    const auto rest = base.parent_path() / (name + L"-removed-" + std::to_wstring(GetTickCount64()) + L".exe");
    require(MoveFileW(self.c_str(), rest.c_str()), "Cannot leave the program folder");
    try { removePrograms(base); }
    catch (const std::exception &) {
        // Windows' app list still points here, so the user can try again.
        fs::create_directories(self.parent_path(), error);
        MoveFileW(rest.c_str(), self.c_str());
        throw;
    }
    MoveFileExW(rest.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, appKey(name).c_str());
}

void removeUserEntries(const std::wstring &name) {
    // Only one installation has entries in the Start menu, on the desktop and at sign-in.
    if (name != L"ChubbyLight") return;
    std::error_code ignored;
    for (const auto &id : {FOLDERID_Programs, FOLDERID_Desktop}) fs::remove(folder(id) / L"ChubbyLight.lnk", ignored);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"ChubbyLight");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\AllFilesystemObjects\\shell\\ChubbyLight");
}

constexpr auto nextSignIn = L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce";

LastOrders::LastOrders(const fs::path &current) {
    // Any program of this user could swap the copy, so it never gets more rights than that.
    if (elevated()) return;
    HKEY key{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, nextSignIn, 0, KEY_QUERY_VALUE, &key)) return;
    const auto prefix = L"\"" + (current / L"features").wstring() + L"\\";
    for (DWORD i = 0;; ++i) {
        wchar_t name[256], text[2048]{};
        DWORD length = DWORD(std::size(name)), size = sizeof(text) - sizeof(wchar_t), type = 0;
        const auto status = RegEnumValueW(key, i, name, &length, nullptr, &type, reinterpret_cast<BYTE *>(text), &size);
        if (status && status != ERROR_MORE_DATA) break;
        const std::wstring order = text;
        const auto end = order.find(L'"', 1);
        if (status || type != REG_SZ || end == order.npos || _wcsnicmp(order.c_str(), prefix.c_str(), prefix.size())) continue;
        std::error_code error;
        const auto program = fs::temp_directory_path(error) / (L"ChubbyLight-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(i) + L".exe");
        if (!error && fs::copy_file(order.substr(1, end - 1), program, error)) orders.push_back({name, order.substr(end + 1), program});
    }
    RegCloseKey(key);
}

LastOrders::~LastOrders() {
    std::error_code ignored;
    for (const auto &order : orders) fs::remove(order.program, ignored);
}

void LastOrders::carryOut() const {
    for (const auto &order : orders) {
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION child{};
        auto command = L"\"" + order.program.wstring() + L"\"" + order.arguments;
        if (!CreateProcessW(order.program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &child)) continue;
        CloseHandle(child.hThread);
        if (WaitForSingleObject(child.hProcess, 15000) == WAIT_OBJECT_0) RegDeleteKeyValueW(HKEY_CURRENT_USER, nextSignIn, order.name.c_str());
        else TerminateProcess(child.hProcess, 1);
        CloseHandle(child.hProcess);
    }
}
