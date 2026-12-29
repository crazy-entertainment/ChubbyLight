#pragma once
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

struct IDXGIFactory1;

namespace chubby {
  // Takes the first screen from the service and then follows its list of admitted PCs. Empty if the service didn't start us.
  std::optional<std::jthread> follow_service();
  bool ready_to_capture();
  // Whether the encoder test from last time still holds, although screens came or went.
  bool same_graphics_card(IDXGIFactory1 *factory);

  // The only place that decides who may watch. A stream that is already running also survives a locked desktop.
  bool may_stream(std::string_view pem, bool running = false);
  bool local_peer(std::uintptr_t socket);
  // Tells the service. False if the viewer may not watch after all.
  bool stream_started(std::string_view pem);
  // Consume pointer presence here. Only actual input continues to Windows.
  bool forward_input(std::string_view pem, std::string_view input);
  bool show_pointer();
  // How far to move the pointer instead of putting it there, while a game holds it and this viewer doesn't know yet.
  std::optional<std::pair<int, int>> movement(const void *viewer, float x, float y, float width, float height);
  bool desktop_available();
  bool output_active();
  bool selected_display(const wchar_t *name, bool primary);
  // Whether the processor encodes instead of the graphics card, see core/encoder_choice.h. Not if it can't do what these viewers want.
  bool processor_encodes(bool able);
  // How long this picture took from the screen to here, in tenths of a millisecond. 0 if it shows nothing new.
  void picture_sent(std::uint16_t took);
  void choose_encoder(bool streaming);
  // Tells the service who encodes from now on, by Sunshine's name for it, or who will in a second.
  void encoder_used(std::string_view name);
  void encoder_wanted(bool processor);

  // Held while the host answers a viewer. A launch can take seconds and must not outlast the end of a session.
  extern std::mutex serving;

  // Whether a request to start has a whole key and names something to start. It never switches the sound device of this PC.
  bool complete(std::string &query);

  // Every request counts, not only the first on a connection: a PC that was removed may have kept one open.
  // Pairing by hand and ending everyone's streams are not for viewers.
  template<class Server>
  void guard(Server &server, std::string &identity) {
    for (auto &[path, methods] : server.resource) {
      const auto name = path.str;
      const bool open = name == "^/serverinfo$" || name == "^/applist$" || name == "^/launch$" || name == "^/resume$";
      for (auto &[method, answer] : methods) {
        answer = [open, answer = answer, deny = server.on_verify_failed, &identity](auto response, auto request) {
          const std::lock_guard lock(serving);
          identity = request->peer_certificate();
          open && complete(request->query_string) && may_stream(identity) ? answer(response, request) : deny(response, request);
        };
      }
    }
  }
}
