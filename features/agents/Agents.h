#pragma once
#include <string>

namespace agents {
    constexpr auto feature = "AI agents";
    // On the PC that is worked on. The service starts it for one other PC of the Hive.
    int guest();
    // First launch only fills missing registrations. Manual setup can repair an old one.
    int connect(bool automatic);
    // On the PC of the agent. Claude Code, Codex and others start it and talk to it with the Model Context Protocol. The name
    // is that of the installation whose service it uses. Only a build under test has one that isn't a Windows service.
    int tools(const std::wstring &installation, bool tested);
}
