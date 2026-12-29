#pragma once
#include "Link.h"

// Files that were copied on the other PC, as the clipboard here offers them. Nothing of them has arrived yet. Whoever
// pastes them, such as Explorer, reads them one after another from the other PC and shows the progress itself.
// This has a thread of its own, because a program that pastes may have to wait for the network.
namespace pasted {
    // Throws while another program keeps the clipboard.
    void offer(Link &link, const std::string &copy);
    // Whether the clipboard still offers them, and how many files programs are reading right now.
    bool offering();
    int reading();
}
