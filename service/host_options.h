#pragma once
#include "household.h"

namespace chubby {
  // How this PC prepares its picture and sound for viewers. The defaults leave the engine's own choices alone.
  Json read_host_options(const Json &options);
  std::string host_config(const Json &options);
}
