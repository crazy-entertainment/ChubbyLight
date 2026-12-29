#pragma once
#include "display_target.h"
#include <string>
#include <vector>

namespace chubby {
  struct Screen {
    std::string id, title;
    RECT area;  // Its place on the desktop. The main screen begins at 0,0.
    CaptureTarget target;
    bool primary() const { return !area.left && !area.top; }
  };
  // Every screen that shows something, the main one first. Empty while Windows has no main screen.
  std::vector<Screen> active_screens();
  // The graphics card that shows a screen. A host tests its encoders on one card.
  LUID graphics_card(const wchar_t *screen);
}
