#include "admission.h"
#include "core/pointer.h"

namespace chubby {
  // Only the thread for input calls this. The pointer has to be asked for often, or the game gets its wild push after all, but not for each of a
  // thousand positions a second.
  std::optional<std::pair<int, int>> movement(const void *viewer, float x, float y, float width, float height) {
    static Movements movements;
    static std::chrono::steady_clock::time_point until;
    static bool game = false;
    const auto now = std::chrono::steady_clock::now();
    if (now >= until) {
      game = pointer_captured();
      until = now + std::chrono::milliseconds(8);
    }
    return movements.since(viewer, x, y, width, height, game, now);
  }
}
