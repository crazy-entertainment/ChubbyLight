#include "viewer.h"
#include "features.h"
#include "display_target.h"
#include <openssl/pem.h>
#include <algorithm>
#include <set>
#include <span>
#include <thread>

namespace chubby {
  using namespace std::chrono_literals;
  namespace {
    std::string pem(X509 *cert) {
      std::unique_ptr<BIO, decltype(&BIO_free)> buf(BIO_new(BIO_s_mem()), BIO_free);
      require(buf && PEM_write_bio_X509(buf.get(), cert) == 1);
      char *text = nullptr;
      auto size = BIO_get_mem_data(buf.get(), &text);
      require(text && size > 0);
      return {text,static_cast<size_t>(size)};
    }

    std::string fingerprint_of(X509 *cert) {
      unsigned char bytes[EVP_MAX_MD_SIZE];
      unsigned size = 0;
      require(X509_digest(cert, EVP_sha256(), bytes, &size) == 1 && size == 32);
      return hex({reinterpret_cast<const char *>(bytes), size});
    }

    // "Which screens do I want?" The main screen needs no words.
    void ask_for_screens(Json &request, const Quality &quality) {
      auto screens = Json::array();
      for (const auto &route : quality.routes) {
        if (!route.feature.empty())
          screens.push_back({{"feature",route.feature},{"width",unsigned(route.width)},{"height",unsigned(route.height)},{"fps",unsigned(route.fps)}});
        else if (!route.screen.empty()) screens.push_back(route.screen);
      }
      // A single monitor keeps the form that every version understands.
      if (screens.size() == 1 && screens[0].is_string()) request["screen"] = screens[0];
      else if (!screens.empty()) request["screens"] = std::move(screens);
      if (quality.shown.is_object()) request["shown"] = quality.shown.at("feature");
    }

    std::string end_reason(const Json &reply) {
      if (reply.value("shuttingDown", false)) return "shutdown";
      if (reply.value("desktopInactive", false)) return "desktop-inactive";
      return {};
    }

    std::string refusal(const Json &reply) {
      if (auto end = end_reason(reply); !end.empty()) return end;
      if (reply.value("limited", false)) return "limited";
      if (reply.contains("feature")) {
        // The launcher shows these words. They come from another PC.
        auto word = [&](const char *key) {
          auto text = reply.at(key).get<std::string>();
          require(!text.empty() && text.size() <= 40 && std::ranges::all_of(text, [](unsigned char c) { return std::isalnum(c) || c == ' '; }));
          return text;
        };
        return "feature:" + word("feature") + ":" + word("reason");
      }
      for (const auto &[key, reason] : {std::pair{"screenMissing","screen-missing"}, {"layoutBusy","layout-busy"},
                                        {"screensChanging","screens-changing"}})
        if (reply.value(key, false)) return reason;
      return "denied";
    }
  }

  static unsigned number(const Json &options, const char *name, unsigned fallback, unsigned max) {
    const auto value = options.value(name, Json(fallback));
    require(value.is_number_unsigned() && value <= max);
    return value.get<unsigned>();
  }

  static ScreenRoute read_route(const Json &request, const Features &features) {
    ScreenRoute route;
    route.width = number(request, "width", route.width, 8192);
    route.height = number(request, "height", route.height, 8192);
    route.fps = number(request, "fps", route.fps, 480);
    route.bitrate = number(request, "bitrate", route.bitrate, 500000);
    require(route.width >= 64 && !(route.width % 2) && route.height >= 64 && !(route.height % 2) &&
            route.fps >= 10 && route.bitrate >= 500);
    route.feature = request.value("feature",std::string{});
    require(route.feature.empty() || features.find(route.feature));
    route.screen = request.value("screen",std::string{});
    require(route.screen.empty() || (route.feature.empty() && valid_id(route.screen)));
    route.display = request.value("display",std::string{});
    require(route.display.size() <= 64);
    auto options = request.value("playback", Json::object());
    require(options.is_object());
    auto choice = [&](const char *name, unsigned fallback, unsigned max) {
      route.playback[name] = number(options, name, fallback, max);
    };
    choice("codec", 0, 3);
    choice("decoder", 0, 2);
    choice("diagnostics", 1, 2);
    choice("mouseMode", 0, 2);
    choice("statsDelay", 2, 10);
    require(route.playback.at("statsDelay") != 0);
    choice("values", 15, 1023);  // One bit for each value and one for graphs, see client/Statistics.h.
    choice("statsSize", 12, 40);
    choice("statsBackground", 90, 100);
    choice("statsText", 0xf6f5fc, 0xffffff);
    choice("statsAlarm", 0xff6b6b, 0xffffff);
    choice("statsNetwork", 25, 200);
    choice("statsLoss", 1, 100);
    choice("statsJitter", 10, 100);
    const auto font = options.value("statsFont", std::string{"Bahnschrift"});
    require(font.size() <= 256);
    route.playback["statsFont"] = font;
    for (const auto name : {"vsync","multiController","gamepadMouse"})
      route.playback[name] = options.value(name, true);
    for (const auto name : {"pacing","mute","hdr"}) route.playback[name] = options.value(name, false);
    for (const auto &[name,value] : options.items()) require(route.playback.contains(name));
    require(!route.playback.at("hdr").get<bool>() || route.playback.at("codec") != 1);
    return route;
  }

  Quality Quality::read(const Json &request, const Features &features) {
    Quality quality;
    quality.fullscreen = request.value("fullscreen",quality.fullscreen);
    quality.desktop = request.value("desktop",quality.desktop);
    quality.exclusive = request.value("exclusive",false);
    require(!quality.exclusive || (quality.fullscreen && !quality.desktop));
    quality.shortcuts = request.value("shortcuts",quality.shortcuts);
    if (request.contains("shown")) {
      quality.shown = request.at("shown");
      require(features.find(quality.shown.at("feature").get<std::string>()) && !quality.shown.contains("pictures"));
      require(!quality.exclusive || !quality.shown.value("combined",false));
    }
    // Usually a single picture, and then the request itself describes it.
    const auto &routes = request.contains("routes") ? request.at("routes") : Json::array({request});
    require(routes.is_array() && !routes.empty() && routes.size() <= capture_slots);
    const bool several = routes.size() > 1;
    require(!several || quality.shown.is_object());
    std::set<std::string> screens;
    for (const auto &entry : routes) {
      auto route = read_route(entry, features);
      if (several) {
        route.playback["mouseMode"] = 1;  // One desktop pointer crosses all pictures.
        // Each picture shows another screen. Those that a feature makes come last.
        require(!route.display.empty() && (!route.screen.empty() || !route.feature.empty()));
        require(route.screen.empty() || (screens.insert(route.screen).second && quality.routes.size() == screens.size() - 1));
      }
      quality.routes.push_back(std::move(route));
    }
    return quality;
  }

  Json Viewer::request(const char *op) {
    auto reply = transport.request(endpoint, endpoint.id, {{"op",op}, {"certificate",fingerprint}});
    // A renewal may be the last reply before the host disappears.
    if (auto end = end_reason(reply); !end.empty()) reason = std::move(end);
    return reply;
  }

  std::string Viewer::open(const std::filesystem::path &runtime, const Quality &quality, std::stop_token stop,
                           const Prompt &prompt, bool again, const std::function<void(const std::string &)> &progress) {
    // The streaming engine receives only a one-session key. The device key never leaves the service.
    Key key(EVP_RSA_gen(2048), EVP_PKEY_free);
    require(bool(key));
    auto cert = certificate(key.get());
    fingerprint = fingerprint_of(cert.get());
    Json next = {{"op","open"}, {"certificate",fingerprint}};
    if (again) next["again"] = true;
    ask_for_screens(next, quality);
    const auto count = quality.routes.size();
    require(count && count <= capture_slots);
    progress(again ? "again" : "ask");
    const auto deadline = std::chrono::steady_clock::now() + 120s;
    while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
      auto reply = transport.request(endpoint, endpoint.id, next);
      next = {{"op","poll"}, {"certificate",fingerprint}};
      if (stop.stop_requested()) return "denied";
      if (reply.at("ok") != true) return refusal(reply);
      const auto challenge = reply.value("challenge", std::string{});
      require(challenge.empty() || challenge == "ask" || challenge == "pin" || challenge == "password");
      auto input = prompt(fingerprint, challenge, reply.value("rejected",false));
      if (!input.empty()) next["credential"] = std::move(input);
      // Once accepted, the viewers can start while the other PC still prepares its screens. They stay invisible.
      if (challenge.empty() && workers.empty())
        for (size_t i = 0; i < count; ++i)
          workers.push_back(std::make_unique<Worker>(runtime / "client" / "ChubbyLight.exe", L"--chubby-stream", Worker::Role::viewer));
      if (reply.at("ready") != true) {
        if (challenge.empty()) {
          const auto doing = reply.value("doing", std::string{});
          progress(doing == "screens" || doing == "host" ? doing : "prepare");
        }
        // A host that stays ready answers at once. A person needs longer.
        std::this_thread::sleep_for(challenge.empty() ? 100ms : 500ms);
        continue;
      }
      require(challenge.empty());
      std::span<const Json> outputs{&reply, 1};
      if (count > 1) {
        outputs = reply.at("outputs").get_ref<const Json::array_t &>();
        require(outputs.size() == count);
      }
      progress("connect");
      std::set<unsigned> slots;
      std::vector<Json> launches;
      const auto client_cert = pem(cert.get()), client_key = private_pem(key.get());
      auto shown = quality.shown;
      for (size_t i = 0; i < count; ++i) {
        const auto &route = quality.routes[i];
        const auto &output = outputs[i];
        if (!route.screen.empty() && output.value("screen",std::string{}) != route.screen) return "screen-missing";
        const auto slot = output.value("slot",Json(0u));
        require(slot.is_number_unsigned() && slot < capture_slots && slots.insert(slot.get<unsigned>()).second);
        const auto port = capture_port(slot.get<unsigned>(), endpoint.address);
        launches.push_back({{"address",endpoint.address}, {"httpsPort",port - 5},
          {"serverCert",output.at("certificate")}, {"clientCert",client_cert}, {"clientKey",client_key},
          {"width",route.width}, {"height",route.height}, {"fps",route.fps},
          {"bitrateKbps",route.bitrate}, {"fullscreen",quality.fullscreen}, {"desktop",quality.desktop},
          {"shortcuts",quality.shortcuts}, {"name",quality.name}, {"display",route.display},
          {"playback",route.playback}});
        if (quality.exclusive) launches.back()["exclusive"] = true;
        if (shown.is_object())
          shown["pictures"].push_back({{"process",workers[i]->id()}, {"width",route.width}, {"height",route.height}, {"display",route.display}});
      }
      if (stop.stop_requested() || !renew() || stop.stop_requested()) return "denied";
      for (size_t i = 0; i < count; ++i) {
        if (!quality.sharedScreen.empty() && reply.value("reflection", false))
          launches[i]["mirrorDisplay"] = std::filesystem::path(quality.sharedScreen).string();
        if (shown.is_object()) launches[i]["shown"] = shown;
        workers[i]->send(launches[i].dump() + "\n");
      }
      return {};
    }
    throw std::runtime_error("Host startup timed out");
  }

  std::vector<DWORD> Viewer::processes() const {
    std::vector<DWORD> ids;
    for (const auto &worker : workers) ids.push_back(worker->id());
    return ids;
  }

  bool Viewer::connected() const {
    return std::ranges::all_of(workers, [](const auto &worker) { return worker->reported('C'); });
  }

  bool Viewer::playing() const {
    return std::ranges::all_of(workers, [](const auto &worker) { return worker->reported('F'); });
  }

  bool Viewer::closing() const {
    return std::ranges::any_of(workers, [](const auto &worker) { return worker->reported('E'); });
  }

  bool Viewer::emergency_stop() const {
    return std::ranges::any_of(workers, [](const auto &worker) { return worker->reported('Q'); });
  }

  bool Viewer::emergency_again() const {
    return std::ranges::any_of(workers, [](const auto &worker) { return worker->reported('Z'); });
  }

  void Viewer::stay() {
    for (const auto &worker : workers) worker->send("{\"stay\":true}\n");
  }

  void Viewer::stop() {
    for (const auto &worker : workers) worker->stop();
  }

  bool Viewer::closed() const {
    return std::ranges::none_of(workers, [](const auto &worker) { return worker->running(); });
  }

  DWORD Viewer::exit_code() const {
    for (const auto &worker : workers) {
      auto code = worker->exit_code();
      if (code != STILL_ACTIVE) return code;
    }
    return STILL_ACTIVE;
  }

  bool Viewer::renew() {
    if (exit_code() != STILL_ACTIVE || device.stream_epoch(endpoint.id) != epoch) return false;
    auto reply = request("renew");
    if (reply.at("ok") != true || device.stream_epoch(endpoint.id) != epoch) return false;
    reply.erase("ok");
    if (reply != state && connected()) {
      state = std::move(reply);
      for (const auto &worker : workers) worker->send(Json{{"desktop",state}}.dump() + "\n");
    }
    return true;
  }

  void Viewer::follow_activity(std::stop_token stop) {
    const Json request = {{"op","activity"},{"certificate",fingerprint}};
    const auto update = [&](const Json &now) {
      if (stop.stop_requested() || device.stream_epoch(endpoint.id) != epoch) return;
      for (size_t i = 0; i < workers.size(); ++i) {
        Json labels = Json::object();
        if (now.contains("typingBy")) labels["typingBy"] = now.at("typingBy");
        if (now.contains("mouseBy") && now.at("picture") == i) {
          labels["mouseBy"] = now.at("mouseBy");
          labels["at"] = now.at("at");
        }
        const auto line = Json{{"activity",labels}}.dump();
        if (line.size() < 1024) workers[i]->send(line + "\n");
      }
    };
    try {
      while (!stop.stop_requested() && device.stream_epoch(endpoint.id) == epoch) {
        transport.follow(endpoint, request, stop, update);
        update(Json::object());
        for (int i = 0; i < 20 && !stop.stop_requested(); ++i) std::this_thread::sleep_for(100ms);
      }
    } catch (const std::exception &) { /* Closing the viewer also closes its input. */ }
  }

  void Viewer::close() {
    stop();
    workers.clear();
    if (fingerprint.empty()) return;
    try { if (reason != "shutdown") request("close"); }
    catch (const std::exception &) { /* The remote lease also expires on its own. */ }
    fingerprint.clear();
  }

  Viewer::~Viewer() { close(); }
}
