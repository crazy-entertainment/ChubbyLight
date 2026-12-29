#pragma once
#include "device.h"
#include "features.h"
#include "transport.h"
#include "worker.h"
#include <chrono>
#include <deque>
#include <thread>

namespace chubby {
  // The door between the same optional feature on two PCs. The program of a feature on one PC asks its service for a
  // channel to another PC. If that PC has the feature, and its user allowed this PC to use it, the service there starts the
  // feature's program, and what the two say to each other passes through. The services never look at it.
  // The program has the normal rights of the user at the PC's screen. Each calling PC gets one of its own, so ending it
  // ends exactly what that PC began. It lives on between channels.
  // A feature can also accompany streams. Then its program runs on the PC that watches as well, for the user there, and the
  // watched PC lets it in as long as it is watched, and ten minutes longer, or until it has finished what it does. That is as
  // visible as the stream, so it needs no permission. The user of either PC can take it away for the other one, and
  // Privacy mode and blocking a PC end it like the stream.
  class Channels {
  public:
    // The folder of this PC's identity also keeps what the programs do for other PCs, out of their reach.
    Channels(Device &device, const Features &features, const std::filesystem::path &directory);
    // Another PC wants a channel. Called on the listener thread. It may watch this PC right now.
    Reply open(const std::string &peer, const Json &request, bool watches = false);
    // Which PCs watch this one right now. The programs hear when that changes.
    void watched_by(const std::set<std::string> &peers);
    // For the features that show it to the user of this PC: who watches, who of them last moved the mouse, whether they still do, and which
    // screens they see. {"watching":[{"name","number"}],"control":0,"moving":true,"screens":["\\\\.\\DISPLAY1"]}. A PC of the Hive has
    // the same number everywhere.
    std::string audience(const Json &now);
    // Which PCs this one watches: their ID and the processes that show them. For the features that accompany streams.
    void watching(const Json &streams);
    // Ends what is no longer allowed. Needed every second.
    void check();
    void allow(const std::string &peer, const std::string &feature, bool enabled);
    // Ends the feature's programs at once and lets nobody in, until the user here allows it again.
    void stop(const std::string &feature, bool enabled);
    void set_receive(const std::string &feature, const std::string &peer, unsigned mask);
    // Whether something that an agent began still runs.
    bool busy();
    Json status();

  private:
    struct Program {
      Worker worker;
      Json tasks = Json::array();
        std::string action, summary;
        std::chrono::steady_clock::time_point last_action{};
      bool watched = false;
      std::jthread reader;
      Program(const std::filesystem::path &file, unsigned mask) :
        worker(file, mask ? L"--guest=" + std::to_wstring(mask) : L"--guest", Worker::Role::guest) {}
      ~Program();
    };
    struct Apply {
      Channels &channels;
      const std::string &feature;
      bool less;
      ~Apply();
    };
    Device &device;
    const Features &features;
    const std::filesystem::path directory, diary;
    std::mutex mutex;
    std::deque<Json> entries;
    int64_t hour = 0;
    std::map<std::string, size_t> written;  // How much of each feature went into the diary in this hour.
    std::map<std::string, std::chrono::steady_clock::time_point> watchers;
    Json streams = Json::array();
    std::map<std::string, std::unique_ptr<Worker>> companions;
    std::map<std::string, std::pair<Json, std::unique_ptr<Worker>>> displays;  // And what they were told last.
    std::map<std::pair<std::string, std::string>, std::unique_ptr<Program>> programs;  // They still use everything above.
    bool allowed(const std::string &peer, const std::string &feature) const;
    static void tell_watched(Program &program, bool watched);
    void tell_companions();
    void keep(Json entry);
    // Throws if it isn't on the disk afterwards.
    void write_down(const std::string &feature, const std::string &peer, const std::string &text,
                    const std::string &action, const std::string &summary);
    void listen(Program &program, const std::string &feature, const std::string &peer, std::stop_token stop);
  };
}
