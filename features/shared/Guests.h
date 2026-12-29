#pragma once
#include "Talk.h"
#include <atomic>
#include <iostream>
#include <thread>

// What a feature does for the other PCs. The service runs it, checks the key of each PC that comes and says who it is. The program
// ends by itself a while after the last one. "hear" gets everything the service says.
template<class Hear, class Serve>
[[noreturn]] void receive(Hear hear, Serve serve) {
    static std::atomic<int> busy = 0;
    std::thread([] {
        for (int quiet = 0; quiet < 60; ++quiet, Sleep(500)) if (busy) quiet = 0;
        ExitProcess(0);
    }).detach();
    for (std::string line; std::getline(std::cin, line);) {
        const auto order = nlohmann::json::parse(line);
        hear(order);
        const auto channel = order.value("channel", std::string{});
        if (channel.empty()) continue;
        ++busy;
        std::thread([serve, channel, peer=order.at("peer").get<std::string>()] {
            try {
                if (auto pipe = chubby::LocalPipe::connect({channel.begin(), channel.end()})) serve(Talk(std::move(pipe)), peer);
            } catch (const std::exception &) { /* It left, or said nonsense. What was complete is there, the rest goes on the next time. */ }
            --busy;
        }).detach();
    }
    ExitProcess(0);
}
