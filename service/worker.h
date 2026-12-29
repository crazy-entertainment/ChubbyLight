#pragma once
#include <mutex>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <windows.h>
#include "local_pipe.h"

namespace chubby {
  // A program of this installation that we start and talk to through inherited pipes.
  class Worker {
  public:
    // A viewer decodes data from another PC, so it gets the user's normal rights, and its picture never outlives us.
    // The host and a feature's program share our rights. They end by themselves when their pipe closes: the host tells
    // its viewers goodbye first, a feature may have screens to put back. A guest does what another PC asks for. It gets the
    // normal rights of the user at the PC's screen, and ends at once together with everything it started. A companion works
    // for the user who watches, in the session of the launcher. A display shows something to the user at the PC's screen.
    enum class Role { host, viewer, feature, guest, companion, display };
    Worker(const std::filesystem::path &program, const std::wstring &arguments, Role role);
    ~Worker();
    void stop();
    // Ends a guest, companion or display and everything it started, whatever state they are in.
    void end();
    // Never waits for one of these three to read. It throws if they have let too much pile up.
    void send(std::string_view bytes);
    bool running() const;
    DWORD exit_code() const;
    DWORD id() const { return pid; }

    // The next complete line from a feature's program. Empty if there is none yet, or if waiting for it ended without one.
    std::string receive(bool wait = false);
    // A viewer writes F with its first picture, Q for the emergency shortcut and E before its picture closes.
    bool reported(char marker) const;
    // A host reports each viewer that reached its video channel, that it has let go of the screen, who encodes, and who will in a second.
    static constexpr std::string_view released = "0000000000000000000000000000000000000000000000000000000000000000",
                                      by_processor = "1111111111111111111111111111111111111111111111111111111111111111",
                                      by_card = "2222222222222222222222222222222222222222222222222222222222222222",
                                      to_processor = "3333333333333333333333333333333333333333333333333333333333333333",
                                      to_card = "4444444444444444444444444444444444444444444444444444444444444444";
    std::string started_stream();
    bool listening(unsigned short port) const;

  private:
    LocalHandle job, process, input, status;
    const Role role;
    bool ordinary() const { return role == Role::guest || role == Role::companion || role == Role::display; }
    DWORD pid{};
    ULONGLONG stopping = 0;
    std::string received;
    // One thread may still tell a viewer something while another one stops it.
    std::mutex sending;
  };
}
