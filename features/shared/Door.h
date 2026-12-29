#pragma once
#include "Place.h"
#include "local_pipe.h"

// The way to the same feature on another PC leads through the service of this one, see service/channels.h.

// The installation this program belongs to: Program Files\ChubbyLight\current\features
inline std::wstring installation() { return this_program().parent_path().parent_path().parent_path().filename().wstring(); }

// The service of an installation runs with the rights of Windows. Only a build under test has one without them.
inline std::unique_ptr<chubby::LocalPipe> knock(const std::wstring &installation, bool installed) {
    for (int i = 0; i < 40; ++i, Sleep(50)) {
        if (auto pipe = chubby::LocalPipe::connect(L"Features." + installation)) {
            if (installed && !pipe->trusted()) throw std::runtime_error("Another program pretends to be ChubbyLight on this PC");
            return pipe;
        }
    }
    throw std::runtime_error("ChubbyLight isn't running on this PC. Start it, or turn on \"Start with Windows\" in its settings");
}
