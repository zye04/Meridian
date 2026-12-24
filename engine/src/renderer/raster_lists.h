#pragma once

// What only the raster path writes and reads, some 400 MiB and with voxels a gigabyte more. Made
// before its first frame (createRasterLists), never for a program that only traces paths. The
// raster path is frozen (docs/history/designs/2026-12-24-engine-structure.md): what is only its
// own gathers here, so that taking it out one day is one cut.

#include "gpu_types.h"

namespace meridian {

struct RasterLists {
  // Culling output, both phases: instance chunks for the instance cull, the BVH traversal's three
  // node queues (cull.glsl), work items for the cluster cull, and the clusters to draw.
  Buffer chunks, nodeQueues, workItems, drawLists;
  // Clusters the early cull found occluded, retested by the late cull; and voxel brick batches
  // phase 0 hid in part, retested in phase 1 (voxel_bricks.comp, Effects::voxelBrickHiz).
  Buffer retestClusters, retestBricks;
  // The voxel lists, once a mesh with voxels was uploaded.
  Buffer voxelInstances;
  bool hasVoxels = false;
};

} // namespace meridian
