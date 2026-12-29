#pragma once
#include "Talk.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>

// The conversation about copies with one other PC, the same on both sides. It outlives the connection: when that breaks,
// questions wait for the next one and are asked again. So a large copy continues where it was. Only ask() ever waits for
// the other PC, for a minute without a sign of life, and never longer than it is told.
class Link {
public:
    struct Side {
        virtual ~Side() = default;
        // The other PC mentions something.
        virtual void told(const nlohmann::json &line) = 0;
        // The other PC wants something, or brings something. Called on a thread that may take its time.
        virtual std::string answer(const nlohmann::json &question, const std::string &data) = 0;
        virtual void connected() {}
    };
    explicit Link(Side &side);
    // Serves one connection until it ends or the next one takes its place.
    void serve(std::shared_ptr<Talk> talk, const nlohmann::json &greeting = nullptr);
    // Without a connection nobody hears it.
    void tell(const nlohmann::json &line);
    // Throws what went wrong over there.
    std::string ask(const nlohmann::json &question, std::string data = {}, unsigned minutes = 5);
    // Asks in the background, one after another. Of several that wait only the newest goes. Tells how it went.
    void bring(nlohmann::json question, std::string data, std::function<void(bool)> done);
    // Ends the connection. The next one is up to the other side of this program.
    void end();

private:
    struct Message {
        std::shared_ptr<Talk> talk;
        nlohmann::json line;
        std::string data;
    };
    struct Question {
        nlohmann::json line;
        std::string data;
        bool done = false;
        std::string answer, problem;
    };
    struct Errand {
        nlohmann::json line;
        std::string data;
        std::function<void(bool)> done;
    };
    Side &side;
    std::mutex mutex;
    std::condition_variable news;
    std::shared_ptr<Talk> talk;
    std::map<int, Question> questions;
    std::deque<Message> outgoing, wanted;
    std::unique_ptr<Errand> errand;
    int last = 0;
    std::atomic<ULONGLONG> heard = GetTickCount64();  // The last sign of life.
    void send(const std::shared_ptr<Talk> &to, nlohmann::json line, std::string data);
    void write();
    void answers();
    void errands();
};
