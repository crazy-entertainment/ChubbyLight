#pragma once
#include "household.h"
#include "display_target.h"

namespace chubby {
  // For a tile in the PC list, for every monitor in the connection window, or for the one screen a stream opens from.
  enum class PreviewSize { tile, monitors, opening, blurred };
  Json capture_preview(const CaptureTarget &target, PreviewSize size, size_t count);
  Json preview_images(const Json &reply, const Json &screens, PreviewSize size, bool blurred = false);
}
