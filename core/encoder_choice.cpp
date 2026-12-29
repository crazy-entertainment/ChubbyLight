#include "encoder_choice.h"
#include <algorithm>

namespace chubby {
  bool EncoderChoice::update(const Second &now) {
    const int late = now.fresh >= 10 ? now.late * 100 / now.fresh : 0;
    // Whoever plays after a render needs the processor back, even if something records the game.
    const int threshold = now.game ? limits.others : std::max(1, limits.others / 3);
    quiet = now.others < threshold ? quiet + 1 : 0;
    if (quiet >= limits.calm) useless = false;
    if (!processor) {
      const bool taken = !useless && now.others >= limits.others && !now.game && late >= limits.late;
      short_of_time = taken ? short_of_time + 1 : short_of_time > 0 ? short_of_time - 1 : 0;
      if (short_of_time < limits.wait) return false;
      short_of_time = worse = 0;
      before = late;
      return processor = true;
    }
    // It is no better than the card was, or can't do what this viewer wants. Then the card does it again until that render is over.
    worse = !now.sent || late >= before ? worse + 1 : 0;
    useless = worse >= 3;
    if (useless || quiet >= limits.calm) processor = false;
    return processor;
  }
}
