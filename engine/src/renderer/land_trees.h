#pragma once

// The forest in the traced scene (renderer_trees.cpp): holds its records on the GPU, cell by cell, and
// every frame writes those that matter. Which tree stands where is the forest's alone to say.

#include "renderer_impl.h"

#include <meridian/forest/forest.h>

#include <atomic>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace meridian {

struct Model;
struct StandTable;
struct TreeModel;

// What the shapes of all species are set together from right before the eye: pieces that move as one.
struct TreePieces {
  struct Shape {
    uint32_t firstPiece = 0, firstBit = 0;
    uint32_t far = 0, all = 0; // bits: as seen from some metres off; and with those for right before the eye behind them
  };
  std::vector<GpuTreePiece> pieces;
  std::vector<GpuTreeBit> bits;
  std::vector<Shape> shapes;
  // Of shape `shape` of a species, drawn as kind `kind` of things. `model`: its meshes, one a draw item. Its place in `shapes`.
  uint32_t add(Renderer::Impl &r, const TreeModel &tree, uint32_t shape, const Model &model, uint32_t kind);
};

struct LandTrees {
  // Where a species' shape is among the kinds of things, and what its model measures.
  struct Look {
    int32_t kind = -1;            // -1: its model is missing, and it stands nowhere
    float tall = 1.0f, wide = 1.0f; // m
    float low = 0.0f;             // its foot over the model's zero, m
    uint32_t pieces = 0;          // in TreePieces::shapes
  };
  // `room`: for so many records of all that stands on the land.
  LandTrees(Renderer::Impl &renderer, std::shared_ptr<const Forest> forest, std::vector<std::vector<Look>> looks, TreePieces pieces, uint32_t room);
  ~LandTrees();

  // Before its caller's first barrier, which is for what is copied.
  void begin(VkCommandBuffer cmd, Vec3 eye);
  // Into the traced scene, beside what the rule puts there: the same records, the same counter.
  // Between its caller's barriers. `horizon`: LandHorizon::address(); 0: what the land hides isn't left out.
  void record(VkCommandBuffer cmd, VkDeviceAddress records, uint32_t most, Vec3 eye, VkDeviceAddress horizon);
  // This frame's wind, and with which of the traced scene's records those of what stands on the land begin. As begin(), before any dispatch.
  void blow(VkCommandBuffer cmd, uint32_t behind, uint32_t turn);
  VkDeviceAddress moved() const { return moves.address; } // tree_moves.glsl

  Renderer::Impl &r;
  std::shared_ptr<const Forest> forest;

private:
  struct Cell {
    Forest::Cell cell;
    uint32_t first = 0, count = 0; // in `trees`
    uint32_t firstPatch = 0; // in `patches`
    Vec3 middle;                   // of the trees in it
    float radius = 0.0f;           // up to their tops, m
    bool there = false;
  };
  void startLoading(Vec3 eye);
  void takeLoaded(bool all);
  std::pair<float, float> sizeOf(const TreeRecord &tree) const;
  GpuTree packed(const TreeRecord &tree) const;

  std::vector<std::vector<Look>> looks; // by species and shape
  std::vector<Cell> cells;
  TreePieces pieces;
  Buffer pieceBuffer, bitBuffer, shapeBuffer; // the same, for the shader
  Buffer air;   // GpuTreeWind
  Buffer moves; // tree_moves.glsl: room for as many as there is for records
  Buffer trees; // GpuTree, room for all cells
  Buffer patches; // GpuTreePatch: of each cell as many as there may be, those that aren't empty
  Buffer found;   // which of them matter in this frame, behind a dispatch of as many groups
  uint32_t patchCount = 0;
  struct Known { // of each tree, for the processor: reading `trees` is slow
    float x = 0, z = 0;
    float larger = 1; // times its model's size
    uint32_t pieces = 0; // Look::pieces
    float wide = 0;      // of its crown, times `larger` by its model, m
  };
  std::vector<Known> known;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline find = VK_NULL_HANDLE, place = VK_NULL_HANDLE, placeParts = VK_NULL_HANDLE;

  std::vector<uint32_t> order; // of `cells`: the nearest first
  std::atomic<uint32_t> next = 0;
  std::mutex mutex;
  std::vector<std::pair<uint32_t, std::vector<TreeRecord>>> loaded;
  std::exception_ptr failure; // of a thread, thrown where the frame takes over what they did
  uint32_t missing = 0; // cells that aren't there yet
  std::vector<std::jthread> threads; // last: they use all of the above
};

} // namespace meridian
