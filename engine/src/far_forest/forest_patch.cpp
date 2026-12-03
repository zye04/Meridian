#include <meridian/far_forest/forest_patch.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <unistd.h>
#include <map>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace meridian {

namespace {

int64_t floorDiv(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

float coverageOf(const float depth[3]) {
  return 1.0f - (std::exp(-depth[0]) + std::exp(-depth[1]) + std::exp(-depth[2])) / 3.0f;
}

// Row-major rotation matrix of a unit quaternion (x, y, z, w): r[a][b] is
// component a of the rotated basis vector b.
std::array<std::array<float, 3>, 3> rotationMatrix(const std::array<float, 4> &q) {
  const float x = q[0], y = q[1], z = q[2], w = q[3];
  return {{{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
           {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
           {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}}};
}

// A template voxel as the tree deposits it: depths along the world axes
// (each the rotated axes' depths weighted by their squared share), the
// normal moment rotated as a tensor, and the projected coverage of a voxel
// scale times the template's over one world voxel.
VoxelPayload deposit(const VoxelPayload &v, const std::array<std::array<float, 3>, 3> &r,
                     float scale) {
  VoxelPayload out = v;
  const float area = scale * scale;
  for (int a = 0; a < 3; ++a) {
    float depth = 0.0f;
    for (int b = 0; b < 3; ++b) {
      depth += r[a][b] * r[a][b] * v.depth[b];
    }
    const float t = 1.0f - area * (1.0f - std::exp(-depth));
    out.depth[a] = -std::log(std::clamp(t, kVoxelMinTransmittance, 1.0f));
  }
  const float m[3][3] = {{v.moment[0], v.moment[3], v.moment[4]},
                         {v.moment[3], v.moment[1], v.moment[5]},
                         {v.moment[4], v.moment[5], v.moment[2]}};
  float rotated[3][3] = {};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      for (int k = 0; k < 3; ++k) {
        for (int l = 0; l < 3; ++l) {
          rotated[i][j] += r[i][k] * m[k][l] * r[j][l];
        }
      }
    }
  }
  out.moment[0] = rotated[0][0];
  out.moment[1] = rotated[1][1];
  out.moment[2] = rotated[2][2];
  out.moment[3] = rotated[0][1];
  out.moment[4] = rotated[0][2];
  out.moment[5] = rotated[1][2];
  out.coverage = coverageOf(out.depth);
  return out;
}

// One cell's bake, before its indices are rebased into the whole bake.
struct CellOut {
  std::vector<Cluster> clusters;
  std::vector<VoxelBrickRef> bricks;
  std::vector<PackedVoxel> voxels;
  std::vector<uint32_t> axis;
  uint64_t deposits = 0;
  uint64_t dropped = 0;
  uint64_t thinned = 0;
};

constexpr int kCellVoxels = static_cast<int>(kCellSize / kPatchVoxelEdge);

uint64_t localKey(int lx, int64_t y, int lz) {
  return (uint64_t(y + (int64_t{1} << 30)) << 16) | uint64_t(lz) << 8 | uint64_t(lx);
}

CellOut bakeCell(const PatchGrid &grid, uint32_t cx, uint32_t cz,
                 std::span<const PatchTemplate> templates, std::span<const DecodedInstance> trees,
                 std::span<const uint32_t> cellTrees, int ring, float maxReach, int margin,
                 int shellLayers) {
  CellOut out;
  // Local voxel (lx, lz) is lattice (ox + lx - margin, oz + lz - margin): the
  // cell, the overhang of its own trees, and a one-voxel ring past that.
  const int span = kCellVoxels + 2 * margin;
  const int64_t ox = std::llround(grid.originX / kPatchVoxelEdge) + int64_t{cx} * kCellVoxels;
  const int64_t oz = std::llround(grid.originZ / kPatchVoxelEdge) + int64_t{cz} * kCellVoxels;
  const float reach = margin * kPatchVoxelEdge + maxReach;
  const float loX = grid.originX + cx * kCellSize - reach;
  const float loZ = grid.originZ + cz * kCellSize - reach;
  const float hiX = loX + kCellSize + 2.0f * reach;
  const float hiZ = loZ + kCellSize + 2.0f * reach;

  // Deposits of every tree reaching the span (for the axis depths), flagged
  // when the tree is the cell's own (only those are the cell's patch: a crown
  // over the border stays with its tree, so a cell switches whole trees).
  struct Deposit {
    uint64_t key;
    bool own;
    VoxelPayload voxel;
  };
  std::vector<Deposit> deposits;
  for (int dz = -ring; dz <= ring; ++dz) {
    for (int dx = -ring; dx <= ring; ++dx) {
      const int64_t nx = int64_t{cx} + dx, nz = int64_t{cz} + dz;
      if (nx < 0 || nz < 0 || nx >= grid.cellsX || nz >= grid.cellsZ) {
        continue;
      }
      const size_t n = size_t(nz) * grid.cellsX + size_t(nx);
      const bool own = dx == 0 && dz == 0;
      for (uint32_t t = cellTrees[n]; t < cellTrees[n + 1]; ++t) {
        const DecodedInstance &tree = trees[t];
        if (tree.prototype >= templates.size() || templates[tree.prototype].voxels.empty() ||
            tree.position.x < loX || tree.position.x > hiX || tree.position.z < loZ ||
            tree.position.z > hiZ) {
          continue;
        }
        const auto r = rotationMatrix(tree.rotation);
        for (const PatchTemplateVoxel &tv : templates[tree.prototype].voxels) {
          const Vec3 c = tv.center * tree.scale;
          const Vec3 p = tree.position + Vec3{r[0][0] * c.x + r[0][1] * c.y + r[0][2] * c.z,
                                              r[1][0] * c.x + r[1][1] * c.y + r[1][2] * c.z,
                                              r[2][0] * c.x + r[2][1] * c.y + r[2][2] * c.z};
          const int64_t lx = int64_t(std::floor(p.x / kPatchVoxelEdge)) - ox + margin;
          const int64_t lz = int64_t(std::floor(p.z / kPatchVoxelEdge)) - oz + margin;
          if (lx < 0 || lz < 0 || lx >= span || lz >= span) {
            continue;
          }
          const int64_t y = int64_t(std::floor(p.y / kPatchVoxelEdge));
          deposits.push_back(
              {localKey(int(lx), y, int(lz)), own, deposit(tv.voxel, r, tree.scale)});
          out.deposits += own ? 1 : 0;
        }
      }
    }
  }
  if (deposits.empty()) {
    return out;
  }
  std::sort(deposits.begin(), deposits.end(),
            [](const Deposit &a, const Deposit &b) { return a.key < b.key; });
  // Every tree's voxels (the medium the axis depths cross), and the cell's
  // own trees' (what the patch draws).
  std::unordered_map<uint64_t, VoxelPayload> voxels, ownVoxels;
  std::vector<VoxelPayload> run, ownRun;
  for (size_t i = 0; i < deposits.size();) {
    size_t j = i;
    run.clear();
    ownRun.clear();
    while (j < deposits.size() && deposits[j].key == deposits[i].key) {
      run.push_back(deposits[j].voxel);
      if (deposits[j].own) {
        ownRun.push_back(deposits[j].voxel);
      }
      ++j;
    }
    voxels[deposits[i].key] = run.size() == 1 ? run[0] : combineVoxels(run);
    if (!ownRun.empty()) {
      ownVoxels[deposits[i].key] = ownRun.size() == 1 ? ownRun[0] : combineVoxels(ownRun);
    }
    i = j;
  }
  // Column tops over every tree's voxels (what stands beside a voxel) and
  // over the cell's own (the shell this patch keeps): a neighbour's taller
  // crown over a column must not thin away the cell's own voxels under it.
  int64_t minY = INT64_MAX, maxY = INT64_MIN;
  std::vector<int64_t> columnTop(size_t(span) * span, INT64_MIN);
  std::vector<int64_t> ownTop(size_t(span) * span, INT64_MIN);
  const auto columnOf = [&](uint64_t key) { return size_t((key >> 8) & 0xFF) * span + (key & 0xFF); };
  for (const auto &[key, v] : voxels) {
    const int64_t y = int64_t(key >> 16) - (int64_t{1} << 30);
    minY = std::min(minY, y);
    maxY = std::max(maxY, y);
    int64_t &top = columnTop[columnOf(key)];
    top = std::max(top, y);
  }
  for (const auto &[key, v] : ownVoxels) {
    int64_t &top = ownTop[columnOf(key)];
    top = std::max(top, int64_t(key >> 16) - (int64_t{1} << 30));
  }
  // Open air beside a voxel: a neighbouring column ends below it.
  const auto sideOpen = [&](int lx, int64_t y, int lz) {
    const int d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const auto &o : d) {
      const int nx = lx + o[0], nz = lz + o[1];
      if (nx < 0 || nz < 0 || nx >= span || nz >= span ||
          columnTop[size_t(nz) * span + nx] < y) {
        return true;
      }
    }
    return false;
  };
  const auto depthAt = [&](int lx, int64_t y, int lz, int axis) {
    const auto it = voxels.find(localKey(lx, y, lz));
    return it == voxels.end() ? 0.0f : it->second.depth[axis];
  };

  // Bricks in (z, x, y) order: a brick column's bricks follow each other.
  struct BrickOut {
    uint64_t occupied = 0;
    std::array<PackedVoxel, 64> voxels{};
    std::array<uint32_t, 64> axis{};
  };
  std::map<std::array<int64_t, 3>, BrickOut> bricks;
  const uint32_t hidden = uint32_t(std::ceil(kVoxelHiddenDepth / kVoxelAxisDepthStep));
  struct Kept {
    uint64_t key;
    VoxelPayload voxel;
    uint32_t word;
  };
  std::vector<Kept> kept;
  // Per column: the depths of the own voxels the shell drops, and the
  // lowest kept voxel (index into kept), which takes them: the column's
  // material collapses into what stays, so the ground stays covered from
  // above and at grazing angles.
  std::vector<std::array<float, 3>> folded(size_t(span) * span, {0.0f, 0.0f, 0.0f});
  const auto fold = [&](size_t column, const VoxelPayload &v) {
    for (int a = 0; a < 3; ++a) {
      folded[column][a] += v.depth[a];
    }
  };
  std::vector<int64_t> lowest(size_t(span) * span, -1);
  struct ColumnShare {
    float weight = 0.0f;
    Vec3 albedo, transmission;
    float transmittance[6] = {};
  };
  std::vector<ColumnShare> shares(size_t(span) * span);
  for (const auto &[key, v] : ownVoxels) {
    const int lx = int(key & 0xFF), lz = int((key >> 8) & 0xFF);
    const int64_t y = int64_t(key >> 16) - (int64_t{1} << 30);
    const size_t column = size_t(lz) * span + lx;
    // Optical depth from the centre out of the forest (every tree's):
    // +x, -x, +y, -y, +z, -z; the whole forest for the hidden test, and
    // within kPatchAxisReach voxels for the stored word, which the shading
    // reads as the crown's own depths, as a tree voxel's (its model's).
    float toward[6], word6[6];
    for (int a = 0; a < 3; ++a) {
      toward[2 * a] = toward[2 * a + 1] = 0.5f * depthAt(lx, y, lz, a);
    }
    const auto march = [&](int s, float d, int64_t step) {
      toward[s] += d;
      if (step <= kPatchAxisReach) {
        word6[s] += d;
      }
    };
    std::copy(toward, toward + 6, word6);
    for (int k = lx + 1; k < span; ++k) march(0, depthAt(k, y, lz, 0), k - lx);
    for (int k = lx - 1; k >= 0; --k) march(1, depthAt(k, y, lz, 0), lx - k);
    for (int64_t k = y + 1; k <= maxY; ++k) march(2, depthAt(lx, k, lz, 1), k - y);
    for (int64_t k = y - 1; k >= minY; --k) march(3, depthAt(lx, k, lz, 1), y - k);
    for (int k = lz + 1; k < span; ++k) march(4, depthAt(lx, y, k, 2), k - lz);
    for (int k = lz - 1; k >= 0; --k) march(5, depthAt(lx, y, k, 2), lz - k);
    uint32_t word = 0;
    bool seen = false;
    const auto quantize = [](float d) {
      return std::min<uint32_t>(15, uint32_t(std::lround(d / kVoxelAxisDepthStep)));
    };
    for (int s = 0; s < 6; ++s) {
      word |= quantize(word6[s]) << (4 * s);
      seen = seen || (s != 3 && quantize(toward[s]) <= hidden);
    }
    // A column's own top always stays: it takes the column's fold.
    if (!seen && ownTop[column] != y) {
      fold(column, v);
      ++out.dropped;
      continue;
    }
    // What the column shows: each voxel weighted by the sky it sees from
    // above (exp of the forest's depth over it) and its coverage.
    {
      const float w = std::exp(-(toward[2] - 0.5f * depthAt(lx, y, lz, 1))) * v.coverage;
      ColumnShare &c = shares[column];
      c.weight += w;
      c.albedo = c.albedo + v.albedo * w;
      c.transmission = c.transmission + v.transmission * w;
      for (int d = 0; d < 6; ++d) {
        c.transmittance[d] += w * std::exp(-word6[d]);
      }
    }
    const int64_t below = ownTop[column] - y;
    if (shellLayers > 0 && below > 0 && (below >= shellLayers || !sideOpen(lx, y, lz))) {
      fold(column, v);
      ++out.thinned;
      continue;
    }
    if (lowest[column] < 0 || int64_t(kept[size_t(lowest[column])].key >> 16) > int64_t(key >> 16)) {
      lowest[column] = int64_t(kept.size());
    }
    kept.push_back({key, v, word});
  }
  for (size_t column = 0; column < folded.size(); ++column) {
    if (lowest[column] >= 0) {
      Kept &k = kept[size_t(lowest[column])];
      VoxelPayload &v = k.voxel;
      for (int a = 0; a < 3; ++a) {
        v.depth[a] += folded[column][a];
      }
      v.coverage = coverageOf(v.depth);
      // The voxel that takes the column answers for it: its colour and its
      // crown depths are the column's seen voxels' average, so it shades
      // as the trees' voxels it stands for would have on average (their
      // sides and lower layers, not only the sunlit tops).
      const ColumnShare &c = shares[column];
      if (c.weight > 0.0f && (folded[column][0] + folded[column][1] + folded[column][2]) > 0.0f) {
        v.albedo = c.albedo * (1.0f / c.weight);
        v.transmission = c.transmission * (1.0f / c.weight);
        k.word = 0;
        for (int d = 0; d < 6; ++d) {
          const float depth = -std::log(std::max(c.transmittance[d] / c.weight, 1e-6f));
          k.word |= std::min<uint32_t>(15, uint32_t(std::lround(depth / kVoxelAxisDepthStep)))
                    << (4 * d);
        }
      }
    }
  }
  for (const Kept &k : kept) {
    const uint64_t key = k.key;
    const int lx = int(key & 0xFF), lz = int((key >> 8) & 0xFF);
    const int64_t y = int64_t(key >> 16) - (int64_t{1} << 30);
    const VoxelPayload &v = k.voxel;
    const uint32_t word = k.word;
    const int64_t gx = ox + lx - margin, gz = oz + lz - margin;
    const std::array<int64_t, 3> b = {floorDiv(gz, 4), floorDiv(gx, 4), floorDiv(y, 4)};
    const uint32_t i =
        uint32_t(gx - b[1] * 4) + 4 * (uint32_t(y - b[2] * 4) + 4 * uint32_t(gz - b[0] * 4));
    BrickOut &brick = bricks[b];
    brick.occupied |= uint64_t{1} << i;
    brick.voxels[i] = packVoxelPayload(v);
    brick.axis[i] = word;
  }

  const uint32_t seed = placementHash(cx, cz, 0x7061);
  Cluster cluster;
  Vec3 lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
  uint32_t clusterVoxels = 0;
  int64_t row = 0;
  const auto close = [&] {
    if (cluster.brickCount == 0) {
      return;
    }
    cluster.voxelEdge = kPatchVoxelEdge;
    cluster.boundsCenter = (lo + hi) * 0.5f;
    cluster.boundsRadius = length(hi - lo) * 0.5f;
    cluster.self = {cluster.boundsCenter, cluster.boundsRadius, FLT_MAX};
    cluster.refined = {cluster.boundsCenter, cluster.boundsRadius, -1.0f};
    cluster.firstVertex = seed + uint32_t(out.clusters.size());
    out.clusters.push_back(cluster);
    cluster = Cluster{};
    lo = {FLT_MAX, FLT_MAX, FLT_MAX};
    hi = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
    clusterVoxels = 0;
  };
  for (const auto &[b, brick] : bricks) {
    const auto count = uint32_t(std::popcount(brick.occupied));
    // A new 16 m row of bricks starts a cluster too: its bounds stay a strip,
    // not the whole cell (one terrain sun sample per cluster, voxel_bricks).
    if (clusterVoxels + count > kPatchClusterVoxels || (cluster.brickCount > 0 && b[0] != row)) {
      close();
    }
    row = b[0];
    if (cluster.brickCount == 0) {
      cluster.firstBrick = uint32_t(out.bricks.size());
    }
    VoxelBrickRef ref;
    ref.origin[0] = int32_t(b[1] * 4);
    ref.origin[1] = int32_t(b[2] * 4);
    ref.origin[2] = int32_t(b[0] * 4);
    ref.firstVoxel = uint32_t(out.voxels.size());
    ref.occupied = brick.occupied;
    out.bricks.push_back(ref);
    for (uint32_t i = 0; i < 64; ++i) {
      if ((brick.occupied >> i) & 1u) {
        out.voxels.push_back(brick.voxels[i]);
        out.axis.push_back(brick.axis[i]);
      }
    }
    const Vec3 origin = Vec3{float(ref.origin[0]), float(ref.origin[1]), float(ref.origin[2])} *
                        kPatchVoxelEdge;
    const Vec3 end = origin + Vec3{1.0f, 1.0f, 1.0f} * (4.0f * kPatchVoxelEdge);
    lo = {std::min(lo.x, origin.x), std::min(lo.y, origin.y), std::min(lo.z, origin.z)};
    hi = {std::max(hi.x, end.x), std::max(hi.y, end.y), std::max(hi.z, end.z)};
    ++cluster.brickCount;
    clusterVoxels += count;
  }
  close();
  return out;
}

} // namespace

PatchTemplate makePatchTemplate(std::span<const VoxelGrid> meshGrids) {
  PatchTemplate t;
  std::vector<const VoxelGrid *> grids;
  for (const VoxelGrid &g : meshGrids) {
    if (!g.bricks.empty()) {
      grids.push_back(&g);
    }
  }
  if (grids.empty()) {
    return t;
  }
  for (const VoxelGrid *g : grids) {
    if (g->edge != grids[0]->edge) {
      throw std::invalid_argument("makePatchTemplate: meshes at different voxel edges");
    }
  }
  VoxelGrid grid = combineVoxelGrids(grids);
  while (grid.edge < kPatchVoxelEdge) {
    grid = mergeVoxelGrid(grid);
  }
  if (grid.edge != kPatchVoxelEdge) {
    throw std::invalid_argument("makePatchTemplate: edge does not reach the patch edge");
  }
  for (const VoxelBrick &brick : grid.bricks) {
    for (uint32_t i = 0; i < 64; ++i) {
      if (!((brick.occupied >> i) & 1u)) {
        continue;
      }
      const Vec3 center = Vec3{brick.origin[0] + float(i % 4) + 0.5f,
                               brick.origin[1] + float(i / 4 % 4) + 0.5f,
                               brick.origin[2] + float(i / 16) + 0.5f} *
                          grid.edge;
      t.voxels.push_back({center, brick.voxels[i]});
      t.reach = std::max(t.reach, std::sqrt(center.x * center.x + center.z * center.z));
    }
  }
  return t;
}

ForestPatches bakeForestPatches(const PatchGrid &grid, std::span<const PatchTemplate> templates,
                                std::span<const DecodedInstance> trees,
                                std::span<const uint32_t> cellTrees, int shellLayers) {
  const uint32_t cellCount = grid.cellsX * grid.cellsZ;
  if (cellTrees.size() != size_t{cellCount} + 1) {
    throw std::invalid_argument("bakeForestPatches: cellTrees needs cellsX * cellsZ + 1 offsets");
  }
  float maxReach = 0.0f;
  for (const DecodedInstance &tree : trees) {
    if (tree.prototype < templates.size()) {
      maxReach = std::max(maxReach, templates[tree.prototype].reach * tree.scale);
    }
  }
  // Own trees overhang the cell by up to maxReach; the axis depths see one
  // voxel past that, from trees up to maxReach beyond it.
  const int margin = int(std::ceil(maxReach / kPatchVoxelEdge)) + 2;
  if (kCellVoxels + 2 * margin > 255) {
    throw std::invalid_argument("bakeForestPatches: crowns reach too far for the local key");
  }
  const int ring = int(std::ceil((margin * kPatchVoxelEdge + maxReach) / kCellSize));

  std::vector<CellOut> cells(cellCount);
  const uint32_t workers = std::clamp<uint32_t>(std::thread::hardware_concurrency(), 1, 64);
  std::vector<std::thread> threads;
  for (uint32_t w = 0; w < workers; ++w) {
    threads.emplace_back([&, w] {
      for (uint32_t c = w; c < cellCount; c += workers) {
        cells[c] = bakeCell(grid, c % grid.cellsX, c / grid.cellsX, templates, trees, cellTrees,
                            ring, maxReach, margin, shellLayers);
      }
    });
  }
  for (std::thread &t : threads) {
    t.join();
  }

  ForestPatches out;
  out.cells.resize(cellCount);
  for (uint32_t c = 0; c < cellCount; ++c) {
    CellOut &cell = cells[c];
    const auto brickBase = uint32_t(out.lod.bricks.size());
    const auto voxelBase = uint32_t(out.lod.voxels.size());
    out.cells[c] = {uint32_t(out.lod.clusters.size()), uint32_t(cell.clusters.size())};
    for (Cluster &cluster : cell.clusters) {
      cluster.firstBrick += brickBase;
      out.lod.clusters.push_back(cluster);
    }
    for (VoxelBrickRef &brick : cell.bricks) {
      brick.firstVoxel += voxelBase;
      out.lod.bricks.push_back(brick);
    }
    out.lod.voxels.insert(out.lod.voxels.end(), cell.voxels.begin(), cell.voxels.end());
    out.lod.voxelAxis.insert(out.lod.voxelAxis.end(), cell.axis.begin(), cell.axis.end());
    out.deposits += cell.deposits;
    out.droppedHidden += cell.dropped;
    out.thinned += cell.thinned;
    cell = CellOut{};
  }
  return out;
}

namespace {

// Bump when the bake's output changes for the same inputs.
constexpr uint32_t kPatchCacheVersion = 5;
constexpr char kPatchCacheMagic[4] = {'M', 'F', 'P', 'C'};

uint64_t fnv1a(uint64_t h, const void *data, size_t bytes) {
  const auto *p = static_cast<const uint8_t *>(data);
  for (size_t i = 0; i < bytes; ++i) {
    h = (h ^ p[i]) * 0x100000001b3ull;
  }
  return h;
}

template <typename T> uint64_t hashSpan(uint64_t h, std::span<const T> v) {
  const uint64_t n = v.size();
  h = fnv1a(h, &n, sizeof n);
  return fnv1a(h, v.data(), v.size_bytes());
}

struct PatchCacheHeader {
  char magic[4];
  uint32_t version;
  uint64_t key;
  uint64_t clusters, bricks, voxels, cells;
  uint64_t deposits, droppedHidden, thinned;
};

// Whether the file holds exactly the header's arrays, checked before any of
// them is sized from the header (a corrupt count would otherwise allocate).
bool cacheSizeMatches(const std::filesystem::path &path, const PatchCacheHeader &h) {
  std::error_code error;
  const uint64_t size = std::filesystem::file_size(path, error);
  if (error) {
    return false;
  }
  uint64_t expected = sizeof h;
  const std::pair<uint64_t, uint64_t> arrays[] = {
      {h.clusters, sizeof(Cluster)},
      {h.bricks, sizeof(VoxelBrickRef)},
      {h.voxels, sizeof(PackedVoxel) + sizeof(uint32_t)},
      {h.cells, sizeof(PatchCell)}};
  for (const auto &[count, bytes] : arrays) {
    if (count > size / bytes) {
      return false;
    }
    expected += count * bytes;
  }
  return expected == size;
}

template <typename T> bool readArray(std::ifstream &in, std::vector<T> &v, uint64_t n) {
  v.resize(n);
  return bool(in.read(reinterpret_cast<char *>(v.data()), std::streamsize(n * sizeof(T))));
}
// Whether a read bake is whole and in range for the grid: every index the
// GPU follows (cell -> clusters -> bricks -> voxels) stays inside its pool.
bool patchesValid(const ForestPatches &p, const PatchGrid &grid) {
  if (p.cells.size() != size_t{grid.cellsX} * grid.cellsZ ||
      p.lod.voxelAxis.size() != p.lod.voxels.size()) {
    return false;
  }
  for (const PatchCell &c : p.cells) {
    if (uint64_t{c.firstCluster} + c.clusterCount > p.lod.clusters.size()) {
      return false;
    }
  }
  for (const Cluster &c : p.lod.clusters) {
    if (c.voxelEdge != kPatchVoxelEdge ||
        uint64_t{c.firstBrick} + c.brickCount > p.lod.bricks.size()) {
      return false;
    }
  }
  for (const VoxelBrickRef &b : p.lod.bricks) {
    if (uint64_t{b.firstVoxel} + uint64_t(std::popcount(b.occupied)) > p.lod.voxels.size()) {
      return false;
    }
  }
  return true;
}

template <typename T> void writeArray(std::ofstream &out, const std::vector<T> &v) {
  out.write(reinterpret_cast<const char *>(v.data()), std::streamsize(v.size() * sizeof(T)));
}

} // namespace

ForestPatches cachedForestPatches(const PatchGrid &grid, std::span<const PatchTemplate> templates,
                                  std::span<const DecodedInstance> trees,
                                  std::span<const uint32_t> cellTrees,
                                  const std::filesystem::path &cacheDir) {
  if (cacheDir.empty()) {
    return bakeForestPatches(grid, templates, trees, cellTrees);
  }
  uint64_t key = 0xcbf29ce484222325ull;
  // Every constant the bake's output depends on, so a change to one misses
  // even without a kPatchCacheVersion bump.
  const uint32_t constants[] = {kPatchCacheVersion,
                                uint32_t(kPatchShellLayers),
                                uint32_t(kPatchAxisReach),
                                kPatchClusterVoxels,
                                uint32_t(sizeof(PackedVoxel)),
                                uint32_t(sizeof(VoxelBrickRef)),
                                uint32_t(sizeof(Cluster)),
                                uint32_t(sizeof(PatchCell)),
                                uint32_t(sizeof(PatchTemplateVoxel)),
                                uint32_t(sizeof(DecodedInstance))};
  const float realConstants[] = {kPatchVoxelEdge, kVoxelHiddenDepth, kVoxelAxisDepthStep,
                                 kVoxelMinTransmittance, kCellSize};
  key = fnv1a(key, constants, sizeof constants);
  key = fnv1a(key, realConstants, sizeof realConstants);
  key = fnv1a(key, &grid, sizeof grid);
  for (const PatchTemplate &t : templates) {
    key = hashSpan(key, std::span<const PatchTemplateVoxel>(t.voxels));
    key = fnv1a(key, &t.reach, sizeof t.reach);
  }
  key = hashSpan(key, trees);
  key = hashSpan(key, cellTrees);

  const std::filesystem::path path = cacheDir / "forest-patches.bin";
  if (std::ifstream in{path, std::ios::binary}) {
    PatchCacheHeader h{};
    ForestPatches p;
    if (in.read(reinterpret_cast<char *>(&h), sizeof h) &&
        std::memcmp(h.magic, kPatchCacheMagic, sizeof h.magic) == 0 &&
        h.version == kPatchCacheVersion && h.key == key && cacheSizeMatches(path, h) &&
        readArray(in, p.lod.clusters, h.clusters) && readArray(in, p.lod.bricks, h.bricks) &&
        readArray(in, p.lod.voxels, h.voxels) && readArray(in, p.lod.voxelAxis, h.voxels) &&
        readArray(in, p.cells, h.cells) && in.peek() == std::char_traits<char>::eof() &&
        patchesValid(p, grid)) {
      p.deposits = h.deposits;
      p.droppedHidden = h.droppedHidden;
      p.thinned = h.thinned;
      return p;
    }
  }
  ForestPatches p = bakeForestPatches(grid, templates, trees, cellTrees);
  PatchCacheHeader h{};
  std::memcpy(h.magic, kPatchCacheMagic, sizeof h.magic);
  h.version = kPatchCacheVersion;
  h.key = key;
  h.clusters = p.lod.clusters.size();
  h.bricks = p.lod.bricks.size();
  h.voxels = p.lod.voxels.size();
  h.cells = p.cells.size();
  h.deposits = p.deposits;
  h.droppedHidden = p.droppedHidden;
  h.thinned = p.thinned;
  std::error_code error;
  std::filesystem::create_directories(cacheDir, error);
  // Per process: launches in other worktrees share the cache directory.
  const std::filesystem::path temporary =
      path.string() + "." + std::to_string(uint64_t(getpid())) + ".tmp";
  {
    std::ofstream out{temporary, std::ios::binary | std::ios::trunc};
    out.write(reinterpret_cast<const char *>(&h), sizeof h);
    writeArray(out, p.lod.clusters);
    writeArray(out, p.lod.bricks);
    writeArray(out, p.lod.voxels);
    writeArray(out, p.lod.voxelAxis);
    writeArray(out, p.cells);
    if (!out) {
      out.close();
      std::filesystem::remove(temporary, error);
      std::fprintf(stderr, "Forest patches: cannot write the cache %s\n", temporary.c_str());
      return p;
    }
  }
  std::filesystem::rename(temporary, path, error);
  if (error) {
    std::filesystem::remove(temporary, error);
    std::fprintf(stderr, "Forest patches: cannot write the cache %s\n", path.c_str());
  }
  return p;
}

} // namespace meridian
