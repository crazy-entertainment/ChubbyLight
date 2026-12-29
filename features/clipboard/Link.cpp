#include "Link.h"
#include <array>
#include <thread>

using nlohmann::json;

namespace {
    constexpr uint64_t largest = 160 * 1024 * 1024;  // The clipboard takes 128 MB at most.
    constexpr ULONGLONG patience = 60000;
    constexpr size_t plenty = 4 * 1024 * 1024, part_size = 65536;
}

Link::Link(Side &owner) : side(owner) {
    // Whoever has something to say leaves it here, so nobody waits for a PC that has stopped reading. Answers come from a
    // thread of their own, too. If both PCs answered while they read, each could wait for the other one.
    for (const auto work : {&Link::write, &Link::answers, &Link::errands}) std::thread([this, work] { (this->*work)(); }).detach();
}

// Only with the lock.
void Link::send(const std::shared_ptr<Talk> &to, json line, std::string data) {
    line["bytes"] = data.size();
    outgoing.push_back({to, std::move(line), std::move(data)});
    news.notify_all();
}

void Link::write() {
    for (std::unique_lock lock(mutex);;) {
        news.wait(lock, [&] { return !outgoing.empty(); });
        const auto next = std::move(outgoing.front());
        outgoing.pop_front();
        lock.unlock();
        try {
            next.talk->say(next.line);
            for (size_t at = 0; at < next.data.size(); at += part_size, heard = GetTickCount64()) next.talk->give(std::string_view(next.data).substr(at, part_size));
        } catch (const std::exception &) { next.talk->end(); }
        lock.lock();
        news.notify_all();
    }
}

void Link::answers() {
    for (std::unique_lock lock(mutex);;) {
        // Someone who only asks and never reads gets no further.
        news.wait(lock, [&] {
            size_t waiting = 0;
            for (const auto &message : outgoing) waiting += message.data.size();
            return !wanted.empty() && waiting < plenty;
        });
        const auto next = std::move(wanted.front());
        wanted.pop_front();
        lock.unlock();
        json line = {{"answer",next.line.at("ask")}};
        std::string data;
        try { data = side.answer(next.line, next.data); }
        catch (const std::exception &error) { line["problem"] = error.what(); }
        lock.lock();
        send(next.talk, line, std::move(data));
    }
}

void Link::errands() {
    for (std::unique_lock lock(mutex);;) {
        news.wait(lock, [&] { return !!errand; });
        const auto next = std::move(errand);
        lock.unlock();
        bool good = true;
        try { ask(next->line, std::move(next->data), 60); }  // Nobody waits for it, and the line may be slow.
        catch (const std::exception &) { good = false; }
        next->done(good);
        lock.lock();
    }
}

void Link::bring(json question, std::string data, std::function<void(bool)> done) {
    std::lock_guard lock(mutex);
    if (errand) errand->done(false);
    errand = std::make_unique<Errand>(std::move(question), std::move(data), std::move(done));
    news.notify_all();
}

void Link::serve(std::shared_ptr<Talk> next, const json &greeting) {
    {
        std::lock_guard lock(mutex);
        if (talk) talk->end();
        talk = next;
        heard = GetTickCount64();
        if (!greeting.is_null()) send(next, greeting, {});
        for (const auto &[number, question] : questions) if (!question.done) send(next, question.line, question.data);
    }
    side.connected();
    try {
        for (;;) {
            const auto line = next->hear();
            // What the other PC announces is only a claim. The memory grows with what really arrives.
            auto left = line.at("bytes").get<uint64_t>();
            if (left > largest) throw std::runtime_error("The other PC sent too much");
            std::string data;
            for (std::array<char, part_size> part; left;) {
                const auto count = next->take(part.data(), size_t(std::min<uint64_t>(part.size(), left)));
                data.append(part.data(), count);
                left -= count;
                heard = GetTickCount64();
            }
            heard = GetTickCount64();
            std::unique_lock lock(mutex);
            if (line.contains("ask")) {
                if (wanted.size() > 20) throw std::runtime_error("The other PC asked too much");
                wanted.push_back({next, line, std::move(data)});
            } else if (line.contains("answer")) {
                if (const auto found = questions.find(line.at("answer").get<int>()); found != questions.end() && !found->second.done) {
                    found->second.answer = std::move(data);
                    found->second.problem = line.value("problem", std::string{});
                    found->second.done = true;
                }
            } else {
                lock.unlock();
                side.told(line);
            }
            news.notify_all();
        }
    } catch (const std::exception &) { /* This connection has ended. */ }
    next->end();
    std::lock_guard lock(mutex);
    for (auto queue : {&wanted, &outgoing}) std::erase_if(*queue, [&](const auto &one) { return one.talk == next; });  // It will ask again.
    if (talk == next) talk.reset();
}

void Link::tell(const json &line) {
    std::lock_guard lock(mutex);
    if (talk) send(talk, line, {});
}

void Link::end() {
    std::lock_guard lock(mutex);
    if (talk) talk->end();
}

std::string Link::ask(const json &question, std::string data, unsigned minutes) {
    std::unique_lock lock(mutex);
    const int number = ++last;
    auto &mine = questions[number];
    mine.line = question;
    mine.line["ask"] = number;
    mine.data = std::move(data);
    if (talk) send(talk, mine.line, mine.data);
    // Another message shows that the other PC is still at work, but it can't go on like this forever.
    const auto start = GetTickCount64();
    while (!mine.done && GetTickCount64() - std::max(start, heard.load()) < patience && GetTickCount64() - start < minutes * 60000ull) news.wait_for(lock, std::chrono::seconds(1));
    const auto result = std::move(mine);
    questions.erase(number);
    if (!result.done) throw std::runtime_error("The other PC doesn't answer");
    if (!result.problem.empty()) throw std::runtime_error(result.problem);
    return result.answer;
}
