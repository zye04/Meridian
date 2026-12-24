#pragma once

// What the traced scene holds, written out as text (renderer_records.cpp).

#include "renderer_impl.h"

namespace meridian {

struct SceneRecords {
  std::optional<std::filesystem::path> path; // asked for: with the next frame
  Buffer readback;

  // Right after the scene is built from the first `count` of its records, before another frame
  // writes over them; and once the frame is under way: waits for `drawn`. Nothing if not asked for.
  void copy(Renderer::Impl &r, VkCommandBuffer cmd, uint32_t count);
  void write(Renderer::Impl &r, VkFence drawn);

private:
  uint32_t count_ = 0;
};

} // namespace meridian
