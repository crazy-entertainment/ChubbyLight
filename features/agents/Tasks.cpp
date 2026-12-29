#include "Tasks.h"
#include "Text.h"
#include "inherited_handles.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

using nlohmann::json;
using Handle = chubby::LocalHandle;

namespace {
    constexpr size_t kept = 4 * 1024 * 1024, answer = 30000;

    void check(bool ok, const char *what) {
        if (!ok) throw std::runtime_error(std::string(what) + ". Windows error " + std::to_string(GetLastError()));
    }

    // One argument, the way every Windows program takes its command line apart.
    std::wstring quoted(const std::wstring &text) {
        std::wstring result = L"\"";
        size_t slashes = 0;
        for (const auto c : text) {
            if (c == L'"') result.append(slashes + 1, L'\\');
            slashes = c == L'\\' ? slashes + 1 : 0;
            result += c;
        }
        return result.append(slashes, L'\\') + L"\"";
    }

    std::wstring system(const wchar_t *program) {
        wchar_t folder[MAX_PATH];
        GetSystemDirectoryW(folder, MAX_PATH);
        return std::wstring(folder) + program;
    }
}

void Tasks::report() {
    auto titles = json::array();
    for (const auto &task : tasks) if (!task->ended && titles.size() < 20) titles.push_back(task->title);
    changed(titles);
}

json Tasks::run(const json &request) {
    const auto command = request.at("command").get<std::string>();
    const auto folder = wide(request.value("folder", std::string{}));
    const bool cmd = request.value("shell", std::string{"powershell"}) == "cmd";
    const auto program = cmd ? system(L"\\cmd.exe") : system(L"\\WindowsPowerShell\\v1.0\\powershell.exe");
    if (cmd && command.find('\n') != command.npos) throw std::runtime_error("cmd takes only one line. Join the commands with &, or use PowerShell");
    // PowerShell needs its own word for UTF-8, and only ends with the code of a program if it is told to.
    auto line = cmd ? L"\"" + program + L"\" /d /s /c \"" + wide(command) + L"\""
        : L"\"" + program + L"\" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command " +
          quoted(L"$ProgressPreference='SilentlyContinue'; $OutputEncoding=[Console]::InputEncoding=[Text.UTF8Encoding]::new($false)\n" +
                 wide(command) + L"\nif ($?) { exit 0 }; if ($LASTEXITCODE) { exit $LASTEXITCODE }; exit 1");
    if (line.size() > 32000) throw std::runtime_error("The command is too long. Write it to a file first and run that");

    auto task = std::make_shared<Task>();
    task->title = command.substr(0, 200);
    task->job.reset(CreateJobObjectW(nullptr, nullptr));
    check(bool(task->job), "Cannot create the task");
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    check(CreatePipe(&read, &write, &inherit, 0), "Cannot start the command");
    Handle input(read);
    task->input = {write, CloseHandle};
    check(CreatePipe(&read, &write, &inherit, 1 << 16), "Cannot start the command");
    Handle output(read), sink(write);
    SetHandleInformation(task->input.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(output.get(), HANDLE_FLAG_INHERIT, 0);
    HANDLE inherited[] = {input.get(), sink.get()};
    chubby::InheritedHandles attributes(inherited);
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = input.get();
    start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = sink.get();
    start.lpAttributeList = attributes.get();
    PROCESS_INFORMATION child{};
    check(CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                         nullptr, folder.empty() ? nullptr : folder.c_str(), &start.StartupInfo, &child),
          "Cannot start the command. Check the folder");
    const Handle thread(child.hThread);
    task->process.reset(child.hProcess);
    // Stopping the task then also stops what it started.
    if (!AssignProcessToJobObject(task->job.get(), child.hProcess) || ResumeThread(child.hThread) == DWORD(-1)) {
        const auto error = GetLastError();
        TerminateProcess(child.hProcess, 1);
        SetLastError(error);
        check(false, "Cannot start the task");
    }

    std::unique_lock lock(mutex);
    task->id = ++last;
    std::erase_if(tasks, [&](const auto &old) { return old->ended && old->id + 20 < last; });
    tasks.push_back(task);
    report();
    std::thread([this, task, output=std::move(output)] {
        char bytes[16384];
        DWORD count = 0;
        while (ReadFile(output.get(), bytes, sizeof(bytes), &count, nullptr) && count) {
            std::lock_guard adding(mutex);
            task->output.append(bytes, count);
            if (task->output.size() > kept) {
                const auto excess = task->output.size() - kept;
                task->output.erase(0, excess);
                task->dropped += task->read < excess ? excess - task->read : 0;
                task->read -= std::min(task->read, excess);
            }
            task->news.notify_all();
        }
        std::lock_guard ending(mutex);
        task->complete = true;
        task->news.notify_all();
    }).detach();
    // A program it left running in the background can hold the output open, so the end is the end of the command itself.
    std::thread([this, task] {
        WaitForSingleObject(task->process.get(), INFINITE);
        std::unique_lock ending(mutex);
        task->news.wait_for(ending, std::chrono::seconds(1), [&] { return task->complete; });
        GetExitCodeProcess(task->process.get(), &task->code);
        task->ended = true;
        task->news.notify_all();
        report();
    }).detach();
    return describe(lock, *task, request.value("wait", 20), false);
}

json Tasks::describe(std::unique_lock<std::mutex> &lock, Task &task, int seconds, bool conversation) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(std::clamp(seconds, 0, 600));
    task.news.wait_until(lock, until, [&] { return task.ended || (conversation && task.output.size() > task.read); });
    // An answer to input is complete when nothing more has come for a second.
    while (conversation && !task.ended && task.news.wait_until(lock, std::min(until, std::chrono::steady_clock::now() + std::chrono::seconds(1))) ==
           std::cv_status::no_timeout) {}
    auto end = std::min(task.output.size(), task.read + answer);
    // Never cut a character in half.
    if (end < task.output.size()) while (end > task.read && (task.output[end] & 0xC0) == 0x80) --end;
    json result = {{"ok",true},{"id",task.id},{"running",!task.ended},{"output",task.output.substr(task.read, end - task.read)},
                   {"more",task.output.size() - end},{"missed",std::exchange(task.dropped, 0)}};
    if (task.ended) result["code"] = task.code;
    task.read = end;
    return result;
}

json Tasks::follow(const json &request) {
    std::unique_lock lock(mutex);
    const auto found = std::ranges::find(tasks, request.at("id").get<int>(), [](const auto &task) { return task->id; });
    if (found == tasks.end()) throw std::runtime_error("There is no task with this number. It may have ended with the program that ran it");
    const auto task = *found;
    if (request.value("stop", false)) check(TerminateJobObject(task->job.get(), 1), "Cannot stop the task");
    if (const auto input = request.value("input", std::string{}); !input.empty() || request.value("end_input", false)) {
        if (!task->input) throw std::runtime_error("The input of this task has already ended");
        // A program that doesn't read its input must not hold up anyone else. The one who writes last ends the input.
        auto end = request.value("end_input", false) ? std::exchange(task->input, nullptr) : task->input;
        std::thread([end=std::move(end), input] {
            DWORD count = 0;
            WriteFile(end.get(), input.data(), DWORD(input.size()), &count, nullptr);
        }).detach();
    }
    return describe(lock, *task, request.value("wait", 20), !request.value("input", std::string{}).empty());
}

json Tasks::list() {
    std::lock_guard lock(mutex);
    auto result = json::array();
    for (const auto &task : tasks) result.push_back({{"id",task->id},{"title",task->title},{"running",!task->ended}});
    return {{"ok",true},{"tasks",result}};
}
