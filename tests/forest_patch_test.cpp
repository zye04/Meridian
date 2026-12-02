#include <doctest/doctest.h>
#include <meridian/forest_patch.h>

#include <bit>
#include <cmath>
#include <vector>

using namespace meridian;

namespace {

VoxelPayload payload(float dx, float dy, float dz, Vec3 albedo) {
  VoxelPayload v;
  v.depth[0] = dx;
  v.depth[1] = dy;
  v.depth[2] = dz;
  v.albedo = albedo;
  v.transmission = {0.02f, 0.04f, 0.01f};
  v.moment[0] = v.moment[1] = v.moment[2] = 1.0f / 3.0f;
  v.roughness = 0.6f;
  v.coverage = 1.0f - (std::exp(-dx) + std::exp(-dy) + std::exp(-dz)) / 3.0f;
  return v;
}

// A 1 m grid filling [lo, lo + size) (multiples of 4 voxels) with one payload.
VoxelGrid block(int lo[3], int size[3], const VoxelPayload &v) {
  VoxelGrid grid;
  grid.edge = 1.0f;
  for (int z = lo[2]; z < lo[2] + size[2]; z += 4) {
    for (int y = lo[1]; y < lo[1] + size[1]; y += 4) {
      for (int x = lo[0]; x < lo[0] + size[0]; x += 4) {
        VoxelBrick brick;
        brick.origin[0] = x;
        brick.origin[1] = y;
        brick.origin[2] = z;
        brick.occupied = ~uint64_t{0};
        brick.voxels.fill(v);
        grid.bricks.push_back(brick);
      }
    }
  }
  return grid;
}

DecodedInstance tree(Vec3 position, float yawRadians = 0.0f, float scale = 1.0f) {
  DecodedInstance t{};
  t.position = position;
  t.rotation = {0.0f, std::sin(0.5f * yawRadians), 0.0f, std::cos(0.5f * yawRadians)};
  t.scale = scale;
  t.prototype = 0;
  return t;
}

struct Totals {
  uint32_t voxels = 0;
  Vec3 albedoWeighted;
  float coverage = 0.0f;
};

Totals cellTotals(const ForestPatches &p, uint32_t cell) {
  Totals t;
  const PatchCell &c = p.cells[cell];
  for (uint32_t k = c.firstCluster; k < c.firstCluster + c.clusterCount; ++k) {
    const Cluster &cluster = p.lod.clusters[k];
    for (uint32_t b = cluster.firstBrick; b < cluster.firstBrick + cluster.brickCount; ++b) {
      const VoxelBrickRef &brick = p.lod.bricks[b];
      for (int i = 0; i < std::popcount(brick.occupied); ++i) {
        const VoxelPayload v = unpackVoxelPayload(p.lod.voxels[brick.firstVoxel + i]);
        t.albedoWeighted = t.albedoWeighted + v.albedo * v.coverage;
        t.coverage += v.coverage;
        ++t.voxels;
      }
    }
  }
  return t;
}

} // namespace

TEST_CASE("patch template merges 1 m voxels to 4 m") {
  int lo[3] = {-4, 0, -4}, size[3] = {8, 8, 8};
  const VoxelGrid grid = block(lo, size, payload(0.5f, 0.5f, 0.5f, {0.1f, 0.2f, 0.05f}));
  const PatchTemplate t = makePatchTemplate(std::span(&grid, 1));
  REQUIRE(t.voxels.size() == 8);
  for (const PatchTemplateVoxel &v : t.voxels) {
    CHECK(std::abs(v.center.x) == doctest::Approx(2.0f));
    CHECK((v.center.y == doctest::Approx(2.0f) || v.center.y == doctest::Approx(6.0f)));
    // Four 1 m voxels in a row along each axis: depth 4 x 0.5.
    CHECK(v.voxel.depth[0] == doctest::Approx(2.0f).epsilon(0.01));
  }
  CHECK(t.reach == doctest::Approx(std::sqrt(8.0f)));
}

TEST_CASE("one tree's patch keeps its coverage-weighted colour") {
  int lo[3] = {-4, 0, -4}, size[3] = {8, 12, 8};
  const Vec3 albedo{0.08f, 0.16f, 0.04f};
  const VoxelGrid grid = block(lo, size, payload(0.25f, 0.25f, 0.25f, albedo));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 1, 1};
  const std::vector<DecodedInstance> trees = {tree({32.0f, 100.0f, 32.0f})};
  const std::vector<uint32_t> cellTrees = {0, 1};
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees);
  REQUIRE(p.cells.size() == 1);
  const Totals t = cellTotals(p, 0);
  CHECK(t.voxels == templates[0].voxels.size());
  CHECK(p.droppedHidden == 0);
  const Vec3 mean = t.albedoWeighted * (1.0f / t.coverage);
  // sqrt(albedo) in 8 bits.
  CHECK(mean.x == doctest::Approx(albedo.x).epsilon(0.05));
  CHECK(mean.y == doctest::Approx(albedo.y).epsilon(0.05));
  CHECK(mean.z == doctest::Approx(albedo.z).epsilon(0.05));
  for (const Cluster &c : p.lod.clusters) {
    CHECK(c.voxelEdge == kPatchVoxelEdge);
    CHECK(c.refined.error < 0.0f);
    uint32_t voxels = 0;
    for (uint32_t b = c.firstBrick; b < c.firstBrick + c.brickCount; ++b) {
      voxels += uint32_t(std::popcount(p.lod.bricks[b].occupied));
    }
    CHECK(voxels <= kPatchClusterVoxels);
  }
  CHECK(p.lod.voxelAxis.size() == p.lod.voxels.size());
}

TEST_CASE("a quarter turn swaps a voxel's x and z depths") {
  int lo[3] = {0, 0, 0}, size[3] = {4, 4, 4};
  const VoxelGrid grid = block(lo, size, payload(0.5f, 0.1f, 0.125f, {0.1f, 0.1f, 0.1f}));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 1, 1};
  const std::vector<DecodedInstance> trees = {tree({30.0f, 0.0f, 30.0f}, 1.5707963f)};
  const std::vector<uint32_t> cellTrees = {0, 1};
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees);
  REQUIRE(p.lod.voxels.size() == 1);
  const VoxelPayload v = unpackVoxelPayload(p.lod.voxels[0]);
  CHECK(v.depth[0] == doctest::Approx(0.5f).epsilon(0.13));
  CHECK(v.depth[2] == doctest::Approx(2.0f).epsilon(0.05));
}

TEST_CASE("a tree on a cell border stays whole in its own cell's patch") {
  int lo[3] = {-8, 0, -8}, size[3] = {16, 8, 16};
  const VoxelGrid grid = block(lo, size, payload(0.3f, 0.3f, 0.3f, {0.1f, 0.1f, 0.1f}));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{-64.0f, 0.0f, 2, 1};
  const std::vector<DecodedInstance> trees = {tree({0.0f, 0.0f, 32.0f})};
  // The tree belongs to cell 1 (x 0..64).
  const std::vector<uint32_t> cellTrees = {0, 0, 1};
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees);
  CHECK(cellTotals(p, 0).voxels == 0);
  CHECK(cellTotals(p, 1).voxels == templates[0].voxels.size());
}

TEST_CASE("voxels hidden inside a dense canopy are dropped") {
  int lo[3] = {-24, 0, -24}, size[3] = {48, 32, 48};
  const VoxelGrid grid = block(lo, size, payload(1.0f, 1.0f, 1.0f, {0.1f, 0.1f, 0.1f}));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 1, 1};
  const std::vector<DecodedInstance> trees = {tree({32.0f, 0.0f, 32.0f})};
  const std::vector<uint32_t> cellTrees = {0, 1};
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees);
  CHECK(p.droppedHidden > 0);
  // The top layer (y 7, lattice) is always seen from above.
  uint32_t top = 0;
  for (const VoxelBrickRef &b : p.lod.bricks) {
    for (uint32_t i = 0; i < 64; ++i) {
      top += ((b.occupied >> i) & 1u) && b.origin[1] + int(i / 4 % 4) == 7 ? 1 : 0;
    }
  }
  CHECK(top == 12 * 12);
  CHECK(p.lod.voxels.size() + p.droppedHidden == templates[0].voxels.size());
}

TEST_CASE("a neighbour's canopy counts toward the axis depths") {
  int lo[3] = {-8, 0, -8}, size[3] = {16, 8, 16};
  const VoxelGrid grid = block(lo, size, payload(1.0f, 1.0f, 1.0f, {0.1f, 0.1f, 0.1f}));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 2, 1};
  // Cell 0's tree at its east border; cell 1's tree right beside it.
  const std::vector<DecodedInstance> trees = {tree({56.0f, 0.0f, 32.0f}),
                                              tree({72.0f, 0.0f, 32.0f})};
  const std::vector<uint32_t> alone = {0, 1, 1};
  const std::vector<uint32_t> both = {0, 1, 2};
  const ForestPatches a = bakeForestPatches(patchGrid, templates, std::span(trees).first(1), alone);
  const ForestPatches b = bakeForestPatches(patchGrid, templates, trees, both);
  REQUIRE(a.lod.voxelAxis.size() > 0);
  // Cell 0's voxels see more forest toward +x with the neighbour there.
  uint32_t deeperPlusX = 0;
  for (size_t i = 0; i < std::min(a.lod.voxelAxis.size(), b.lod.voxelAxis.size()); ++i) {
    deeperPlusX += (b.lod.voxelAxis[i] & 15u) > (a.lod.voxelAxis[i] & 15u) ? 1 : 0;
  }
  CHECK(deeperPlusX > 0);
}
