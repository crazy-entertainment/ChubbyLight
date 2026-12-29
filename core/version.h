#pragma once

namespace chubby {
  // Both the package inventory and the household invitation must match this build. Raise it only when PCs can't get along with older ones
  // any more, because then a Hive can't update itself and every PC needs the new file by hand.
  inline constexpr unsigned release = 1;
  // A selection has one bit for each optional feature, see features/*/feature.json. The highest bit marks a publisher.
  inline constexpr unsigned most_features = 0x7fffffff;
  // The bits of "Host" and "Viewer". Until 28 December 2026 every version brought both without saying so, so a selection of such a version has neither.
  inline constexpr unsigned roles = 256 | 512;
}
