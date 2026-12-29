// The feature "AI agents": an agent on one PC of the Hive works on another one. The same program runs on both sides.
#include "Agents.h"
#include "Door.h"
#include <cstdio>
#include <exception>

int wmain(int argc, wchar_t **argv) try {
    if (argc == 2 && !wcscmp(argv[1], L"--guest")) return agents::guest();
    if (argc == 2 && !wcscmp(argv[1], L"--connect")) return agents::connect(false);
    if (argc == 2 && !wcscmp(argv[1], L"--register")) return agents::connect(true);
    const bool tested = argc == 3 && !wcscmp(argv[1], L"--installation");
    return agents::tools(tested ? argv[2] : installation(), tested);
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
