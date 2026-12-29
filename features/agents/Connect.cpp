#include "Agents.h"
#include "Files.h"
#include "Place.h"
#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;

namespace agents {
    namespace {
        fs::path home() { return _wgetenv(L"USERPROFILE"); }

        std::string content(const fs::path &file) {
            std::stringstream text;
            text << std::ifstream(file, std::ios::binary).rdbuf();
            return text.str();
        }

        // Claude Code changes this file itself all the time, so only its own program may write it.
        bool claude(const std::wstring &program, bool automatic) {
            if (automatic) {
                const auto file = home() / L".claude.json";
                if (fs::exists(file)) {
                    const auto config = nlohmann::json::parse(content(file), nullptr, false);
                    if (!config.is_object()) return false;
                    if (config.contains("mcpServers") && config.at("mcpServers").contains("chubbylight"))
                        return config.at("mcpServers").at("chubbylight").value("command", "") == narrow(program);
                }
            }
            wchar_t found[32768];
            fs::path tool = home() / L".local/bin/claude.exe";
            if (automatic && !fs::exists(tool)) {
                tool = place(FOLDERID_RoamingAppData) / L"npm/claude.cmd";
                if (!fs::exists(tool)) return false;
            }
            if (!fs::exists(tool)) {
                if (!SearchPathW(nullptr, L"claude", L".exe", DWORD(std::size(found)), found, nullptr) &&
                    !SearchPathW(nullptr, L"claude", L".cmd", DWORD(std::size(found)), found, nullptr)) return false;
                tool = found;
            }
            const auto run = [&](const std::wstring &arguments) {
                auto line = tool.extension() == L".cmd" ? L"cmd.exe /d /s /c \"\"" + tool.wstring() + L"\" " + arguments + L"\"" : L"\"" + tool.wstring() + L"\" " + arguments;
                STARTUPINFOW start{sizeof(start)};
                PROCESS_INFORMATION child{};
                if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, home().c_str(), &start, &child)) return false;
                DWORD code = 1;
                if (WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(child.hProcess, &code);
                else TerminateProcess(child.hProcess, 1);
                CloseHandle(child.hThread);
                CloseHandle(child.hProcess);
                return code == 0;
            };
            if (!automatic) run(L"mcp remove --scope user chubbylight");  // One from an older installation.
            return run(L"mcp add --scope user chubbylight -- \"" + program + L"\"");
        }

        bool codex(const std::wstring &program, bool automatic) {
            const auto custom = _wgetenv(L"CODEX_HOME");
            const auto file = (custom && *custom ? fs::path(custom) : home() / L".codex") / L"config.toml";
            if (!file.is_absolute() || program.find(L'\'') != program.npos) return false;
            if (!fs::exists(file.parent_path())) return false;
            const bool exists = fs::exists(file);
            const auto before = content(file);
            if (exists && before.size() != fs::file_size(file)) return false;
            const std::string section = "[mcp_servers.chubbylight]";
            const auto command = "command = '" + narrow(program) + "'";
            auto text = before;
            const auto start = text.find(section);
            if (start == text.npos) {
                if (text.find("chubbylight") != text.npos) return false;
                if (!text.empty() && text.back() != '\n') text += '\n';
                text += "\n" + section + "\n" + command + "\ntool_timeout_sec = 660\n";
            } else {
                // Only repair the command line we wrote. Leave custom settings and other tables alone.
                if ((start && text[start - 1] != '\n') || text.find(section, start + 1) != text.npos) return false;
                const auto line = text.find_first_not_of("\r\n", start + section.size());
                if (line == text.npos || line == start + section.size()) return false;
                const auto old = text.substr(line, text.find_first_of("\r\n", line) - line);
                if (old == command) return true;
                if (automatic || !old.starts_with("command = '") || !old.ends_with("'") || old.find('\'', 11) != old.size() - 1) return false;
                text.replace(line, old.size(), command);
            }
            wchar_t temp[MAX_PATH];
            if (!GetTempFileNameW(file.parent_path().c_str(), L"cl", 0, temp)) return false;
            std::ofstream out(temp, std::ios::binary);
            out << text;
            out.close();
            if (out && (exists ? content(file) == before && ReplaceFileW(file.c_str(), temp, nullptr, 0, nullptr, nullptr)
                               : MoveFileW(temp, file.c_str()))) return true;
            DeleteFileW(temp);
            return false;
        }
    }

    int connect(bool automatic) {
        const auto program = this_program();
        // Test builds and the setup preview must never register themselves.
        if (automatic && program.parent_path().parent_path().parent_path().parent_path() != place(FOLDERID_ProgramFiles)) return 0;
        const bool second = codex(program, automatic), first = claude(program, automatic);
        std::cout << (first && second ? "Claude Code and Codex know your other PCs from their next start on."
                      : first ? "Claude Code knows your other PCs from its next start on."
                      : second ? "Codex knows your other PCs from its next start on."
                      : "No agents linked. Try Set up after installing Claude Code or Codex.") << std::endl;
        return 0;
    }
}
