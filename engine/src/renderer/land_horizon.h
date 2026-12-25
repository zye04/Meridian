#pragma once

// What the land hides from the eye (land_horizon.comp, land_horizon.glsl): made anew every frame, asked by
// whatever is about to put far things into the traced scene. It knows only heights.

#include "renderer_impl.h"

namespace meridian {

struct LandHorizon {
  explicit LandHorizon(Renderer::Impl &renderer);
  ~LandHorizon();
  LandHorizon(const LandHorizon &) = delete;
  LandHorizon &operator=(const LandHorizon &) = delete;

  // Then whoever reads it waits for this compute pass to be done.
  void record(VkCommandBuffer cmd, Vec3 eye);
  VkDeviceAddress address() const { return buffer.address; }

private:
  static constexpr uint32_t kDirections = 2048, kRings = 256; // must match land_horizon.glsl
  Renderer::Impl &r;
  Buffer buffer;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline look = VK_NULL_HANDLE;
};

} // namespace meridian
