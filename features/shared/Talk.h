#pragma once
#include "local_pipe.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstring>
#include <stdexcept>

// A conversation with the same feature on another PC: lines of JSON, and files in between as they are. That PC can be hijacked or
// hang, so nothing it does may take all the memory here or make anyone wait forever.
class Talk {
public:
    // The other side has left. What it said last can still be heard.
    struct Gone : std::runtime_error {
        Gone() : std::runtime_error("The connection to the other PC ended") {}
    };
    // False in the middle of a file, where a line would become part of it.
    bool between = true;

    explicit Talk(std::unique_ptr<chubby::LocalPipe> channel) : pipe(std::move(channel)) {}

    void say(const nlohmann::json &line) {
        give(line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n");
    }

    // It may have nothing to say for hours. Someone who waits for an answer says how long.
    nlohmann::json hear(DWORD timeout = INFINITE) {
        for (size_t searched = 0;;) {
            if (const auto end = buffer.find('\n', start + searched); end != buffer.npos) {
                auto line = nlohmann::json::parse(buffer.begin() + start, buffer.begin() + end, [](int depth, auto, auto &) {
                    if (depth > 16) throw std::runtime_error("The other PC sent nonsense");
                    return true;
                });
                start = end + 1;
                return line;
            }
            searched = buffer.size() - start;
            if (searched > longest) throw std::runtime_error("The other PC sent too much");
            more(timeout);
        }
    }

    void give(std::string_view bytes) {
        if (!pipe->write(bytes, patience)) throw Gone();
    }

    size_t take(char *to, size_t size) {
        if (start == buffer.size()) more(5 * patience);  // Windows may still be fetching the file from the cloud over there.
        size = std::min(size, buffer.size() - start);
        std::memcpy(to, buffer.data() + start, size);
        start += size;
        return size;
    }

    // Ends it from another thread.
    void end() { pipe->stop(); }

private:
    static constexpr size_t longest = 16 * 1024 * 1024;
    static constexpr DWORD patience = 60000;
    std::unique_ptr<chubby::LocalPipe> pipe;
    std::string buffer;
    size_t start = 0;

    void more(DWORD timeout) {
        buffer.erase(0, std::exchange(start, 0));
        if (!pipe->read(buffer, timeout)) throw Gone();
    }
};
