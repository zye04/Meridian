#pragma once

// What stands on the land near the eye (renderer_stands.cpp), and what has left it and moves by
// itself (renderer_loose.cpp): the owner of all that belongs to them.

#include "renderer_impl.h"

#include <array>
#include <utility>
#include <vector>

namespace meridian {

struct LandStands {
  explicit LandStands(Renderer::Impl &renderer) : r(renderer) {}
  ~LandStands();

  // Into the traced scene's records from `behind` on; how many of them to read.
  uint32_t record(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind, Vec3 eye);
  float seen() const; // so many times its extent away a thing is there
  uint32_t room() const { return most + Renderer::kMostLoose; } // of records in the traced scene

  Renderer::Impl &r;
  std::vector<GroundStand> kinds;
  std::vector<float> extents; // of each kind, m at size 1
  std::vector<GpuStand> table; // as `stands` and `meshes` have them
  std::vector<GpuStandMesh> shapes;
  Buffer stands, meshes, tints, fars, counter, gusts;
  std::array<Buffer, kFramesInFlight> counted;
  std::array<bool, kFramesInFlight> used{};
  uint32_t lately = 0; // the most there were in the last second or so
  uint32_t count = 0;  // two frames ago
  uint32_t most = 0;   // as many as the GPU's memory has room for
  float fit = 1.0f;    // how far they are seen, times what is asked for, as room and time allow
  float ms = 0.0f;     // what the traced scene takes to put together, lately
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline place = VK_NULL_HANDLE, blow = VK_NULL_HANDLE;

  // ---- What has left it ----
  struct Loose {
    Renderer::LooseThing thing;
    uint32_t kind = 0;    // in `kinds`
    bool there = false;
    bool drawn = false; // once at least: it was somewhere a frame ago
    Vec3 began;         // where the land had it, and how
    Quat beganTurn;
    std::array<std::array<float, 4>, 3> now{}; // as it was drawn last
  };
  std::vector<Loose> loose; // by slot
  std::vector<Renderer::StandSquare> left;
  uint32_t leftVersion = 0;
  struct LooseFrame {
    Buffer things;  // GpuLooseHead, then GpuLooseThing by slot
    Buffer records; // for the traced scene
    Buffer left;    // GpuLeftHead, then the squares: a table by their hash
    uint32_t leftVersion = 0;
  };
  std::array<LooseFrame, kFramesInFlight> looseFrames;
  void setLoose(std::span<const Renderer::LooseThing> things, std::span<const Renderer::StandSquare> left);
  uint32_t recordLoose(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind, Vec3 eye);
  VkDeviceAddress looseThings(uint32_t frameSlot) const { return loose.empty() ? 0 : looseFrames[frameSlot].things.address; }
  VkDeviceAddress leftSquares(uint32_t frameSlot); // brings the frame's table up to date
  void makeLooseFrames();

private:
  void refit();
};

} // namespace meridian
