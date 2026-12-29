#pragma once
#include <windows.h>
#include <chrono>
#include <map>
#include <optional>
#include <utility>

namespace chubby {
  // What Windows says about the pointer and the window in front.
  struct Pointer {
    bool hidden = false, pressed = false, captured = false;  // Captured: that window gets every movement.
    POINT at{};
    RECT clip{}, desktop{}, window{}, monitor{};
    HWND front = nullptr;
  };
  // A game hides the pointer and holds on to it. It then needs movements instead of positions. Text fields and players
  // hide it as well, but leave it where it is.
  class GamePointer {
    HWND game = nullptr;

  public:
    bool update(const Pointer &now);
  };
  bool pointer_captured();
  // Where the pointer is on this screen (such as "\\\\.\\DISPLAY1"), from 0 to 65535 each way. Nothing while it is on another one.
  std::optional<std::pair<int, int>> pointer_on(const wchar_t *screen);

  // A viewer hears within a second that a game has taken the pointer. Until then it sends positions, and a game that puts the pointer back into its
  // middle would take each of them for a wild push. This makes movements of them for that moment. Whoever goes on with positions after that means
  // them: a finger on a phone, several screens at once, or someone who chose so.
  class Movements {
    using Clock = std::chrono::steady_clock;
    struct Last { float x, y, width, height; };
    std::map<const void *, Last> last;
    Clock::time_point taken;
    bool held = false;

  public:
    // How far this viewer has moved since its last position, or nothing if the position itself counts. Every position has to come by here, with
    // whether a game holds the pointer.
    std::optional<std::pair<int, int>> since(const void *viewer, float x, float y, float width, float height, bool game, Clock::time_point now);
  };
}
