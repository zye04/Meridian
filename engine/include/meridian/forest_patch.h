#pragma once

// Forest patch proxies (docs/superpowers/specs/2026-12-02-forest-patch-proxies-design.md):
// per 64 m placement cell, its trees baked into one set of voxel clusters on
// the world lattice, drawn through the voxel brick path in place of the
// trees once a patch voxel projects under the voxel LOD threshold. This is
// the CPU bake: each far prototype's 4 m template from its meshes' 1 m far
// voxels, then the placed trees' templates deposited into each cell.

#include <meridian/cluster.h>
#include <meridian/placement.h>
#include <meridian/voxelize.h>

#include <cstdint>
#include <span>
#include <vector>

namespace meridian {

// The patch voxel edge (m). A cell is 16 voxels across.
constexpr float kPatchVoxelEdge = 4.0f;
// A patch cluster holds at most this many voxels: one voxel_bricks.comp
// workgroup's listing.
constexpr uint32_t kPatchClusterVoxels = 64;

// A template voxel: its centre in the prototype's frame and its payload.
struct PatchTemplateVoxel {
  Vec3 center;
  VoxelPayload voxel;
};
struct PatchTemplate {
  std::vector<PatchTemplateVoxel> voxels;
  // The largest horizontal distance of a voxel centre from the origin.
  float reach = 0.0f;
};

// A prototype's meshes' far voxels (any power-of-two edge up to
// kPatchVoxelEdge) as one 4 m template: combined where they coincide, then
// merged (mergeVoxelGrid) up to the patch edge.
PatchTemplate makePatchTemplate(std::span<const VoxelGrid> meshGrids);

// The cells a bake covers: cell (x, z) spans [origin + 64 (x, z), + 64);
// the origin is a multiple of 64.
struct PatchGrid {
  float originX = 0.0f;
  float originZ = 0.0f;
  uint32_t cellsX = 0;
  uint32_t cellsZ = 0;
};

// One cell's clusters: ClusterLod::clusters first.. (count of them).
struct PatchCell {
  uint32_t firstCluster = 0;
  uint32_t clusterCount = 0;
};

struct ForestPatches {
  // Voxel clusters only (bricks, voxels, voxelAxis), world lattice.
  ClusterLod lod;
  std::vector<PatchCell> cells;
  uint64_t deposits = 0;
  uint64_t droppedHidden = 0;
};

// trees: every tree, in cell order; cellTrees: per cell its first tree
// (cellsX * cellsZ + 1 offsets). templates: by prototype (empty: not drawn).
// A tree deposits each template voxel at the nearest world voxel, its
// depths and normal moment rotated with it and its projected coverage
// scaled by scale^2; deposits in one voxel combine (combineVoxels). A cell's
// patch holds its own trees whole, crowns over the border included, so a
// cell switches whole trees and neighbouring patches may share lattice
// voxels. Each voxel gets its optical depth out of the forest (every tree's
// voxels, the neighbours' too) along the six axes (ClusterLod::voxelAxis);
// voxels hidden from every direction but below are dropped (the far view
// never looks up).
ForestPatches bakeForestPatches(const PatchGrid &grid, std::span<const PatchTemplate> templates,
                                std::span<const DecodedInstance> trees,
                                std::span<const uint32_t> cellTrees);

} // namespace meridian
