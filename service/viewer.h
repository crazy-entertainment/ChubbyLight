#pragma once
#include "device.h"
#include "transport.h"
#include "worker.h"
#include <functional>
#include <stop_token>

namespace chubby {
  class Features;

  // One picture of a stream: what it shows of the other PC, and how it appears here.
  struct ScreenRoute {
    // A monitor of the other PC, or the feature there that makes a screen. Neither means its main screen.
    std::string screen, feature;
    int width = 1920, height = 1080, fps = 60, bitrate = 20000;
    std::string display;
    Json playback = Json::object();
  };

  struct Quality {
    static Quality read(const Json &request, const Features &features);
    std::vector<ScreenRoute> routes;
    bool fullscreen = true, desktop = false;  // The second one is a Windows desktop of its own.
    bool exclusive = false;
    // The feature that shows more than one picture, with its own wishes. Only the viewers understand those.
    Json shown;
    bool shortcuts = false;
    std::string name;
    std::wstring sharedScreen;  // Local screen already being watched by this peer.
  };

  // Watches another PC. It asks for a session there, starts a viewer for each picture and keeps the session alive.
  class Viewer {
  public:
    Viewer(Transport &net, const Endpoint &peer, const Device &local, uint64_t epoch) :
      transport(net), endpoint(peer), device(local), epoch(epoch) {}
    ~Viewer();
    using Prompt = std::function<std::string(const std::string &, const std::string &, bool)>;
    // Empty if the pictures are on their way, otherwise the reason as the launcher knows it. Again asks for a new host
    // after an attempt that failed before its first picture.
    std::string open(const std::filesystem::path &runtime, const Quality &quality, std::stop_token stop,
                     const Prompt &prompt, bool again, const std::function<void(const std::string &)> &progress);
    // Ends the picture at once. close() also waits for it and tells the other PC, which may no longer answer.
    void stop();
    bool closed() const;
    void close();
    // Why the other PC ended it, if it said so.
    const std::string &farewell() const { return reason; }
    bool renew();
    void follow_activity(std::stop_token stop);
    std::vector<DWORD> processes() const;
    bool connected() const;
    bool playing() const;
    bool closing() const;
    bool emergency_stop() const;
    bool emergency_again() const;
    // Whether the other PC has a stream open itself, as of the last renewal. An older version doesn't say.
    bool has_activity() const { return state.value("activity", false); }
    bool nested() const { return state.value("stream", true); }
    // The shortcut closed another stream instead of this one.
    void stay();
    DWORD exit_code() const;

  private:
    Transport &transport;
    Endpoint endpoint;
    const Device &device;
    const uint64_t epoch;
    std::vector<std::unique_ptr<Worker>> workers;
    std::string fingerprint;
    std::string reason;
    Json state = Json::object();  // What the other PC last said about its desktop.
    Json request(const char *operation);
  };
}
