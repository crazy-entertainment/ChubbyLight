#pragma once
#include "local_pipe.h"
#include <nlohmann/json.hpp>
#include <condition_variable>
#include <functional>
#include <list>
#include <mutex>
#include <string>

// The commands that agents of one PC run here. A command that takes longer than the agent wants to wait goes on, and the
// agent comes back for it, also after the connection broke.
class Tasks {
public:
    explicit Tasks(std::function<void(const nlohmann::json &)> tell) : changed(std::move(tell)) {}
    nlohmann::json run(const nlohmann::json &request);
    // Sends input or stops it if asked to, then waits for new output or the end.
    nlohmann::json follow(const nlohmann::json &request);
    nlohmann::json list();

private:
    struct Task {
        int id;
        std::string title, output;
        chubby::LocalHandle job, process;
        std::shared_ptr<void> input;
        size_t read = 0, dropped = 0;  // How far the agent has read, and what it was too slow for.
        bool complete = false, ended = false;  // All output is there, and the command itself has ended.
        DWORD code = 0;
        std::condition_variable news;
    };
    std::mutex mutex;
    std::list<std::shared_ptr<Task>> tasks;
    int last = 0;
    const std::function<void(const nlohmann::json &)> changed;
    void report();
    nlohmann::json describe(std::unique_lock<std::mutex> &lock, Task &task, int seconds, bool conversation);
};
