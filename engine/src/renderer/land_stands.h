#pragma once

// What stands on the land near the eye (renderer_stands.cpp), and what has left it and moves by
// itself (renderer_loose.cpp): the owner of all that belongs to them.

#include "renderer_impl.h"

#include <meridian/geometry/model.h>

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace meridian {

// All kinds of things that stand on the land, as the GPU reads them: the rule's (GroundStand) first,
// then those that records say (LandTrees). A kind's place here is its number in the traced scene.
struct StandTable {
  std::vector<GpuStand> stands;
  std::vector<GpuStandMesh> meshes;
  std::vector<std::array<float, 4>> tints; // two each
  std::vector<GpuFarShape> fars = std::vector<GpuFarShape>(1); // 0: none
  std::vector<float> extents; // m at size 1
  bool add(Renderer::Impl &r, const GroundStand &kind, const Model &model, const std::string &file);
  // The parts of kind `of`: every node of `model` is one, where it stands in it. No level, no look from
  // afar: they are only for right before the eye. How many there are.
  uint32_t addParts(Renderer::Impl &r, size_t of, const Model &model, const std::string &file);
};

struct LandStands {
  explicit LandStands(Renderer::Impl &renderer);
  ~LandStands();

  // Into the traced scene's records from `behind` on; how many of them to read.
  uint32_t record(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind, Vec3 eye);
  float seen() const; // so many times its extent away a thing is there
  uint32_t room() const { return most + Renderer::kMostLoose; } // of records in the traced scene

  Renderer::Impl &r;
  std::vector<GroundStand> kinds; // the rule's; the forest's come after them in the tables
  std::unique_ptr<struct LandTrees> trees; // none: a place without
  std::unique_ptr<struct LandHorizon> horizon; // what the land hides of them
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
  VkPipeline place = VK_NULL_HANDLE, blow = VK_NULL_HANDLE, press = VK_NULL_HANDLE;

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
    Buffer left;    // GpuLeftSquare: a table by their hash
    Buffer pressers; // GpuPresser
    uint32_t leftVersion = 0;
  };
  std::array<LooseFrame, kFramesInFlight> looseFrames;
  void setLoose(std::span<const Renderer::LooseThing> things, std::span<const Renderer::StandSquare> left);
  uint32_t recordLoose(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind, Vec3 eye);
  VkDeviceAddress looseThings(uint32_t frameSlot) const { return loose.empty() ? 0 : looseFrames[frameSlot].things.address; }
  VkDeviceAddress leftSquares(uint32_t frameSlot); // brings the frame's table up to date
  void makeLooseFrames();
  // What presses the plants (land_press.comp). Two parts: the head has to be there before the pass.
  std::vector<Renderer::Presser> pressers;
  float pressSeconds = 0;   // of the world's time in this frame
  float pressFor = 0;       // so long there is still something to see of what was pressed, s
  std::array<int32_t, 2> pressCentre{};
  bool pressing = false; // the last frame did
  void beginPress(VkCommandBuffer cmd, Vec3 eye);
  void recordPress(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t turn, Vec3 eye);

private:
  void refit();
};

} // namespace meridian
