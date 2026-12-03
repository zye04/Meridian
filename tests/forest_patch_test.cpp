#include <doctest/doctest.h>
#include <meridian/far_forest/forest_patch.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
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
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees, 0);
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
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees, 0);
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
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees, 0);
  CHECK(p.droppedHidden > 0);
  // The top layer (y 7, lattice) is always seen from above.
  uint32_t top = 0;
  for (const VoxelBrickRef &b : p.lod.bricks) {
    for (uint32_t i = 0; i < 64; ++i) {
      top += ((b.occupied >> i) & 1u) && b.origin[1] + int(i / 4 % 4) == 7 ? 1 : 0;
    }
  }
  CHECK(top == 12 * 12);
  CHECK(p.lod.voxels.size() + p.droppedHidden + p.thinned == templates[0].voxels.size());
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

TEST_CASE("the shell keeps the top and open sides, and the column's vertical depth") {
  // A 48 x 32 x 48 m canopy: 12 x 8 x 12 patch voxels of vertical depth 1.
  int lo[3] = {-24, 0, -24}, size[3] = {48, 32, 48};
  const VoxelGrid grid = block(lo, size, payload(0.25f, 0.25f, 0.25f, {0.1f, 0.1f, 0.1f}));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 1, 1};
  const std::vector<DecodedInstance> trees = {tree({32.0f, 0.0f, 32.0f})};
  const std::vector<uint32_t> cellTrees = {0, 1};
  const ForestPatches thin = bakeForestPatches(patchGrid, templates, trees, cellTrees, 1 << 30);
  const ForestPatches two = bakeForestPatches(patchGrid, templates, trees, cellTrees, 2);
  const ForestPatches whole = bakeForestPatches(patchGrid, templates, trees, cellTrees, 0);
  CHECK(whole.thinned == 0);
  CHECK(whole.lod.voxels.size() + whole.droppedHidden == 12 * 8 * 12);
  // Inner columns keep only their top voxel; the 44 edge columns (open air
  // beside) keep all 8 with unlimited layers, their top 2 with 2.
  CHECK(thin.lod.voxels.size() == 10 * 10 + 44 * 8);
  CHECK(thin.thinned + thin.droppedHidden == 10 * 10 * 7);
  CHECK(two.lod.voxels.size() == 10 * 10 + 44 * 2);
  // Every column's depths are kept: summed over kept voxels.
  std::map<std::pair<int, int>, std::array<float, 3>> depths;
  for (const VoxelBrickRef &b : thin.lod.bricks) {
    int k = 0;
    for (uint32_t i = 0; i < 64; ++i) {
      if ((b.occupied >> i) & 1u) {
        const VoxelPayload v = unpackVoxelPayload(thin.lod.voxels[b.firstVoxel + k++]);
        auto &d = depths[{b.origin[0] + int(i % 4), b.origin[2] + int(i / 16)}];
        for (int a = 0; a < 3; ++a) {
          d[a] += v.depth[a];
        }
      }
    }
  }
  REQUIRE(depths.size() == 12 * 12);
  for (const auto &[column, depth] : depths) {
    for (float d : depth) {
      CHECK(d == doctest::Approx(8.0f).epsilon(0.05));
    }
  }
}

TEST_CASE("the patch cache returns the bake, and rebakes when an input changes") {
  int lo[3] = {-8, 0, -8}, size[3] = {16, 16, 16};
  const VoxelGrid grid = block(lo, size, payload(0.3f, 0.3f, 0.3f, {0.1f, 0.2f, 0.1f}));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 1, 1};
  std::vector<DecodedInstance> trees = {tree({32.0f, 0.0f, 32.0f})};
  const std::vector<uint32_t> cellTrees = {0, 1};
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / "meridian-forest-patch-cache-test";
  std::filesystem::remove_all(dir);
  const ForestPatches baked = bakeForestPatches(patchGrid, templates, trees, cellTrees);
  const ForestPatches first = cachedForestPatches(patchGrid, templates, trees, cellTrees, dir);
  REQUIRE(std::filesystem::exists(dir / "forest-patches.bin"));
  const ForestPatches second = cachedForestPatches(patchGrid, templates, trees, cellTrees, dir);
  for (const ForestPatches *p : {&first, &second}) {
    REQUIRE(p->lod.voxels.size() == baked.lod.voxels.size());
    CHECK(std::memcmp(p->lod.voxels.data(), baked.lod.voxels.data(),
                      baked.lod.voxels.size() * sizeof(PackedVoxel)) == 0);
    CHECK(p->lod.voxelAxis == baked.lod.voxelAxis);
    CHECK(p->lod.bricks.size() == baked.lod.bricks.size());
    CHECK(p->lod.clusters.size() == baked.lod.clusters.size());
    CHECK(p->cells.size() == baked.cells.size());
    CHECK(p->thinned == baked.thinned);
  }
  trees[0].position.x = 20.0f;
  const ForestPatches moved = cachedForestPatches(patchGrid, templates, trees, cellTrees, dir);
  const ForestPatches movedBaked = bakeForestPatches(patchGrid, templates, trees, cellTrees);
  REQUIRE(moved.lod.bricks.size() == movedBaked.lod.bricks.size());
  CHECK(moved.lod.bricks[0].origin[0] == movedBaked.lod.bricks[0].origin[0]);
  CHECK(moved.lod.bricks[0].origin[0] != baked.lod.bricks[0].origin[0]);
  std::filesystem::remove_all(dir);
}

TEST_CASE("the voxel that takes a column answers for the column's seen voxels") {
  // Two stacked 4 m layers per column: a sky-facing top (albedo 0.3) and a
  // layer under it (albedo 0.05), dense enough that the shell keeps the top
  // only (inner columns).
  int topLo[3] = {-24, 4, -24}, topSize[3] = {48, 4, 48};
  int lowLo[3] = {-24, 0, -24}, lowSize[3] = {48, 4, 48};
  VoxelGrid top = block(topLo, topSize, payload(0.1f, 0.1f, 0.1f, {0.3f, 0.3f, 0.3f}));
  const VoxelGrid low = block(lowLo, lowSize, payload(0.1f, 0.1f, 0.1f, {0.05f, 0.05f, 0.05f}));
  top.bricks.insert(top.bricks.end(), low.bricks.begin(), low.bricks.end());
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&top, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 1, 1};
  const std::vector<DecodedInstance> trees = {tree({32.0f, 0.0f, 32.0f})};
  const std::vector<uint32_t> cellTrees = {0, 1};
  const ForestPatches thin = bakeForestPatches(patchGrid, templates, trees, cellTrees, 1);
  const ForestPatches whole = bakeForestPatches(patchGrid, templates, trees, cellTrees, 0);
  REQUIRE(thin.thinned > 0);
  // The inner columns' top voxel: darker than the top layer alone, lighter
  // than the layer under it, and its sky up no clearer than the top's own.
  float topAlbedo = 0.0f, thinAlbedo = 0.0f;
  uint32_t topUp = 0, thinUp = 0;
  const auto innerTop = [](const ForestPatches &p, float &albedo, uint32_t &up) {
    for (const VoxelBrickRef &b : p.lod.bricks) {
      int k = 0;
      for (uint32_t i = 0; i < 64; ++i) {
        if (!((b.occupied >> i) & 1u)) {
          continue;
        }
        const uint32_t slot = b.firstVoxel + k++;
        const int x = b.origin[0] + int(i % 4), y = b.origin[1] + int(i / 4 % 4),
                  z = b.origin[2] + int(i / 16);
        if (x == 8 && z == 8 && y == 1) {
          albedo = unpackVoxelPayload(p.lod.voxels[slot]).albedo.x;
          up = (p.lod.voxelAxis[slot] >> 8) & 15u;
        }
      }
    }
  };
  innerTop(whole, topAlbedo, topUp);
  innerTop(thin, thinAlbedo, thinUp);
  CHECK(topAlbedo == doctest::Approx(0.3f).epsilon(0.05));
  CHECK(thinAlbedo < topAlbedo * 0.97f);
  CHECK(thinAlbedo > 0.05f);
  CHECK(thinUp >= topUp);
}

TEST_CASE("a neighbour's taller crown over a column leaves the cell its own shell") {
  // Cell 0's low tree at its east border; cell 1's tall tree beside it, its
  // crown reaching over cell 0's border columns, above cell 0's crown.
  int lowLo[3] = {-8, 0, -8}, lowSize[3] = {16, 8, 16};
  int tallLo[3] = {-16, 12, -8}, tallSize[3] = {32, 8, 16};
  const VoxelGrid low = block(lowLo, lowSize, payload(0.5f, 0.5f, 0.5f, {0.1f, 0.1f, 0.1f}));
  const VoxelGrid tall = block(tallLo, tallSize, payload(0.5f, 0.5f, 0.5f, {0.1f, 0.1f, 0.1f}));
  std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&low, 1)),
                                          makePatchTemplate(std::span(&tall, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 2, 1};
  std::vector<DecodedInstance> trees = {tree({56.0f, 0.0f, 32.0f}), tree({72.0f, 0.0f, 32.0f})};
  trees[1].prototype = 1;
  const std::vector<uint32_t> cellTrees = {0, 1, 2};
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees);
  // Every column of cell 0's tree keeps a voxel holding the column's depth.
  std::map<std::pair<int, int>, float> depthY;
  const PatchCell &c = p.cells[0];
  for (uint32_t k = c.firstCluster; k < c.firstCluster + c.clusterCount; ++k) {
    const Cluster &cluster = p.lod.clusters[k];
    for (uint32_t b = cluster.firstBrick; b < cluster.firstBrick + cluster.brickCount; ++b) {
      const VoxelBrickRef &brick = p.lod.bricks[b];
      int n = 0;
      for (uint32_t i = 0; i < 64; ++i) {
        if ((brick.occupied >> i) & 1u) {
          const VoxelPayload v = unpackVoxelPayload(p.lod.voxels[brick.firstVoxel + n++]);
          depthY[{brick.origin[0] + int(i % 4), brick.origin[2] + int(i / 16)}] += v.depth[1];
        }
      }
    }
  }
  CHECK(depthY.size() == 4 * 4);
  for (const auto &[column, depth] : depthY) {
    // Two 4 m voxels of 4 x 0.5 each.
    CHECK(depth == doctest::Approx(4.0f).epsilon(0.05));
  }
}

TEST_CASE("a truncated or corrupt patch cache is rebaked, not trusted") {
  int lo[3] = {-8, 0, -8}, size[3] = {16, 16, 16};
  const VoxelGrid grid = block(lo, size, payload(0.3f, 0.3f, 0.3f, {0.1f, 0.2f, 0.1f}));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 1, 1};
  const std::vector<DecodedInstance> trees = {tree({32.0f, 0.0f, 32.0f})};
  const std::vector<uint32_t> cellTrees = {0, 1};
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / "meridian-forest-patch-cache-corrupt-test";
  std::filesystem::remove_all(dir);
  const ForestPatches baked = cachedForestPatches(patchGrid, templates, trees, cellTrees, dir);
  const std::filesystem::path file = dir / "forest-patches.bin";
  const auto size0 = std::filesystem::file_size(file);
  // Truncated: the header still says every array is there.
  std::filesystem::resize_file(file, size0 - 8);
  const ForestPatches truncated = cachedForestPatches(patchGrid, templates, trees, cellTrees, dir);
  CHECK(truncated.lod.voxels.size() == baked.lod.voxels.size());
  CHECK(std::filesystem::file_size(file) == size0);
  // A brick pointing past the voxel pool, behind a valid header.
  {
    std::fstream f{file, std::ios::in | std::ios::out | std::ios::binary};
    // After the 72-byte header and the clusters.
    const auto brickOffset = 72 + baked.lod.clusters.size() * sizeof(Cluster);
    VoxelBrickRef bad = baked.lod.bricks[0];
    bad.firstVoxel = 1u << 30;
    f.seekp(std::streamoff(brickOffset));
    f.write(reinterpret_cast<const char *>(&bad), sizeof bad);
  }
  const ForestPatches corrupt = cachedForestPatches(patchGrid, templates, trees, cellTrees, dir);
  REQUIRE(!corrupt.lod.bricks.empty());
  CHECK(corrupt.lod.bricks[0].firstVoxel == baked.lod.bricks[0].firstVoxel);
  // A header whose voxel count no file could hold: rebaked before any array
  // is sized from it (no allocation failure).
  {
    std::fstream f{file, std::ios::in | std::ios::out | std::ios::binary};
    const uint64_t huge = uint64_t{1} << 60;
    f.seekp(32);
    f.write(reinterpret_cast<const char *>(&huge), sizeof huge);
  }
  const ForestPatches counted = cachedForestPatches(patchGrid, templates, trees, cellTrees, dir);
  CHECK(counted.lod.voxels.size() == baked.lod.voxels.size());
  CHECK(std::filesystem::file_size(file) == size0);
  for (const auto &entry : std::filesystem::directory_iterator(dir)) {
    CHECK(entry.path().extension() != ".tmp");
  }
  std::filesystem::remove_all(dir);
}

TEST_CASE("the default shell keeps tops and three layers of open walls") {
  int lo[3] = {-24, 0, -24}, size[3] = {48, 32, 48};
  const VoxelGrid grid = block(lo, size, payload(0.25f, 0.25f, 0.25f, {0.1f, 0.1f, 0.1f}));
  const std::vector<PatchTemplate> templates = {makePatchTemplate(std::span(&grid, 1))};
  const PatchGrid patchGrid{0.0f, 0.0f, 1, 1};
  const std::vector<DecodedInstance> trees = {tree({32.0f, 0.0f, 32.0f})};
  const std::vector<uint32_t> cellTrees = {0, 1};
  const ForestPatches p = bakeForestPatches(patchGrid, templates, trees, cellTrees);
  // 12 x 12 columns of 8 voxels: inner columns keep their top, the 44 edge
  // columns (open air beside) their top 3 layers.
  CHECK(kPatchShellLayers == 3);
  CHECK(p.lod.voxels.size() == 10 * 10 + 44 * 3);
  CHECK(p.lod.voxels.size() + p.thinned + p.droppedHidden == 12 * 8 * 12);
}

// The shaders carry their own copy of the 4 m patch edge (cell_cull.comp's
// switch test, voxel_shading.glsl's far-matte distance): each must match.
TEST_CASE("shader copies of the patch voxel edge match kPatchVoxelEdge") {
  const std::pair<const char *, const char *> copies[] = {
      {"cluster_lod/cell_cull.comp", "const float kPatchVoxelEdge = "},
      {"voxels/voxel_shading.glsl", "const float kFarMatteVoxelEdge = "}};
  for (const auto &[file, declaration] : copies) {
    std::ifstream in{std::filesystem::path(MERIDIAN_SHADER_DIR) / file};
    REQUIRE(in);
    std::stringstream text;
    text << in.rdbuf();
    const std::string source = text.str();
    const size_t at = source.find(declaration);
    INFO(file);
    REQUIRE(at != std::string::npos);
    CHECK(std::stof(source.substr(at + std::strlen(declaration))) == kPatchVoxelEdge);
  }
}
