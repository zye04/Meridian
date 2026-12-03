#pragma once

// Forest patch proxies (docs/history/designs/2026-12-02-forest-patch-proxies-design.md):
// per 64 m placement cell, its trees baked into one set of voxel clusters on
// the world lattice, drawn through the voxel brick path in place of the
// trees once a patch voxel projects under the voxel LOD threshold. This is
// the CPU bake: each far prototype's 4 m template from its meshes' 1 m far
// voxels, then the placed trees' templates deposited into each cell.

#include <meridian/cluster_lod/cluster.h>
#include <meridian/placement/placement.h>
#include <meridian/voxels/voxelize.h>

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace meridian {

// The patch voxel edge (m). A cell is 16 voxels across.
constexpr float kPatchVoxelEdge = 4.0f;
// A patch cluster holds at most this many voxels: one voxel_bricks.comp
// workgroup's listing.
constexpr uint32_t kPatchClusterVoxels = 64;
// The patch keeps its shell as seen from above: each column's top voxel of
// the cell's own trees, and voxels fewer than kPatchShellLayers layers under
// it that have open air beside (a neighbouring column ends below them): the
// canopy's walls at forest edges, which an oblique view sees over the meadow
// in front. The far view looks down on the
// canopy, so the voxels under the shell only add stacked quads; their
// optical depths (all three axes) fold into the column's lowest kept voxel,
// so the column covers the ground as before from above and at grazing
// angles.
constexpr int kPatchShellLayers = 3;
// A patch voxel's axis word (the depths its shading reads: leaf ambient,
// self-shadow, crown fill) sums the forest within this many voxels of it,
// about a crown's half-width at 4 m, as a tree voxel's word holds only its
// own crown; over the whole forest the patches shaded darker than the trees
// they replace.
constexpr int kPatchAxisReach = 1;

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
  uint64_t thinned = 0;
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
// never looks up). Under the shell (shellLayers; 0 keeps every voxel)
// voxels are thinned.
ForestPatches bakeForestPatches(const PatchGrid &grid, std::span<const PatchTemplate> templates,
                                std::span<const DecodedInstance> trees,
                                std::span<const uint32_t> cellTrees,
                                int shellLayers = kPatchShellLayers);

// bakeForestPatches through the cache file cacheDir/forest-patches.bin
// (empty: no cache), keyed by a hash of every input and kPatchCacheVersion;
// a miss or an unreadable file bakes and rewrites it (an unwritable cache
// only warns). One file, overwritten on a change, so stale bakes don't pile up.
ForestPatches cachedForestPatches(const PatchGrid &grid, std::span<const PatchTemplate> templates,
                                  std::span<const DecodedInstance> trees,
                                  std::span<const uint32_t> cellTrees,
                                  const std::filesystem::path &cacheDir);

} // namespace meridian
