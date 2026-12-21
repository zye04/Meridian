#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace meridian {

// What Renderer::buildChangedShaders found.
struct ShaderReload {
  uint32_t pipelines = 0; // built and waiting for applyShaders
  // Changed shaders that only run while the world loads: they need a restart.
  std::vector<std::string> loadOnly;
  std::string error; // not empty: nothing was built, the old shaders stay
};

} // namespace meridian
