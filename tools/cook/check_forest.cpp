#include "check_forest.h"

#include <meridian/forest/causes.h>
#include <meridian/forest/forest.h>
#include <meridian/geometry/kind_shape.h>
#include <meridian/terrain/solid_ground.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace meridian::cook {

namespace {

// How far a place is from a triangle (Ericson, Real-Time Collision Detection, 5.1.5).
float distanceTo(Vec3 p, Vec3 a, Vec3 b, Vec3 c) {
  const Vec3 ab = b - a, ac = c - a, ap = p - a, bp = p - b, cp = p - c;
  const float d1 = dot(ab, ap), d2 = dot(ac, ap), d3 = dot(ab, bp), d4 = dot(ac, bp), d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d1 <= 0 && d2 <= 0) {
    return length(ap);
  }
  if (d3 >= 0 && d4 <= d3) {
    return length(bp);
  }
  if (d6 >= 0 && d5 <= d6) {
    return length(cp);
  }
  const float vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) {
    return length(ap - ab * (d1 / (d1 - d3)));
  }
  if (vb <= 0 && d2 >= 0 && d6 <= 0) {
    return length(ap - ac * (d2 / (d2 - d6)));
  }
  if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
    return length(bp - (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6))));
  }
  const float whole = va + vb + vc;
  return whole > 0 ? length(ap - ab * (vb / whole) - ac * (vc / whole)) : length(ap);
}

// On a steep face what is a hand's breadth beside the ground is metres over it: so not by height.
float offGround(const GroundPiece &piece, Vec3 p) {
  float best = INFINITY;
  for (size_t t = 0; t < piece.indices.size(); t += 3) {
    const Vec3 a = piece.from + piece.places[piece.indices[t]], b = piece.from + piece.places[piece.indices[t + 1]], c = piece.from + piece.places[piece.indices[t + 2]];
    if (std::max({a.x, b.x, c.x}) + best < p.x || std::min({a.x, b.x, c.x}) - best > p.x || std::max({a.z, b.z, c.z}) + best < p.z || std::min({a.z, b.z, c.z}) - best > p.z) {
      continue;
    }
    best = std::min(best, distanceTo(p, a, b, c));
  }
  return best;
}

} // namespace

bool checkForest(const std::filesystem::path &place, const std::filesystem::path &assets) {
  const std::shared_ptr<const Land> land = Land::open(place, assets, assets / "cooked");
  const std::shared_ptr<const Forest> forest = Forest::open(land, place);
  if (!forest) {
    std::printf("%s has no trees\n", place.c_str());
    return true;
  }
  land->cover(); // waits for it: not a cell's own time
  std::set<uint64_t> keys;
  std::vector<TreeRecord> some;
  std::vector<double> took;
  size_t trees = 0;
  for (const Forest::Cell cell : forest->cells()) {
    const auto start = std::chrono::steady_clock::now();
    const std::vector<TreeRecord> here = forest->cell(cell);
    took.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    trees += here.size();
    for (size_t k = 0; k < here.size(); ++k) {
      keys.insert(here[k].key);
      if (k % 97 == 0) {
        some.push_back(here[k]);
      }
    }
  }
  std::ranges::sort(took);
  std::printf("%zu trees in %zu cells; a cell takes %.2f ms in the middle, %.2f at most\n", trees, took.size(), took[took.size() / 2], took.back());
  const SolidGround ground(land, measureKinds(land->recipe(), assets, land->cooked()));
  std::vector<float> off(some.size());
  std::atomic<size_t> next = 0;
  {
    std::vector<std::jthread> threads;
    for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency() / 2); ++t) {
      threads.emplace_back([&] {
        for (size_t k = next++; k < some.size(); k = next++) {
          const auto piece = ground.piece(static_cast<int32_t>(std::floor(some[k].x / SolidGround::kWide)), static_cast<int32_t>(std::floor(some[k].z / SolidGround::kWide)));
          off[k] = offGround(piece, {some[k].x, some[k].y, some[k].z});
        }
      });
    }
  }
  std::vector<float> moved;
  for (const TreeRecord &tree : some) { // from the middle of its surveyed square, as its key has it
    const int32_t i = static_cast<int32_t>(tree.key >> 24 & 0xFFFFFF) - (1 << 23), j = static_cast<int32_t>(tree.key & 0xFFFFFF) - (1 << 23);
    moved.push_back(std::max({static_cast<float>(i) - tree.x, tree.x - static_cast<float>(i + 1), static_cast<float>(j) - tree.z, tree.z - static_cast<float>(j + 1), 0.0f}));
  }
  std::ranges::sort(moved);
  std::printf("out of their surveyed square metre: %zu of %zu, %.2f m at most\n", static_cast<size_t>(moved.end() - std::ranges::upper_bound(moved, 0.0f)), moved.size(), moved.back());
  std::vector<float> far(off);
  std::ranges::sort(far);
  const auto at = [&](double share) { return 100.0f * far[static_cast<size_t>(share * static_cast<double>(far.size() - 1))]; };
  std::printf("feet of %zu trees off the walker's ground: %.1f cm in the middle, %.1f for 9 of 10, %.1f for 99 of 100, %.1f at most\n", far.size(), at(0.5), at(0.9), at(0.99), at(1.0));
  for (size_t k = 0; k < some.size(); ++k) {
    if (off[k] > 0.1f) {
      std::printf("  %.1f %.1f %.1f: %.2f m\n", some[k].x, some[k].y, some[k].z, off[k]);
    }
  }
  if (keys.size() != trees) {
    std::printf("%zu trees share a key\n", trees - keys.size());
  }
  return keys.size() == trees && at(0.9) <= 5.0f && at(1.0) <= 100.0f * 1.05f * SolidGround::kCell;
}

void writeTrees(const std::filesystem::path &place, const std::filesystem::path &assets, const std::filesystem::path &out) {
  const std::shared_ptr<const Land> land = Land::open(place, assets, assets / "cooked");
  const std::shared_ptr<const Forest> forest = Forest::open(land, place);
  if (!forest) {
    throw std::runtime_error(place.string() + " has no trees");
  }
  TreeSurvey all;
  const Heightfield &heights = land->heights();
  const float x = 0.5f * heights.spacing * static_cast<float>(heights.width), z = 0.5f * heights.spacing * static_cast<float>(heights.height);
  all.squares = {{-x, -z, x, z}};
  for (const TreeSpecies &species : forest->species()) {
    all.kinds.push_back(species.id);
  }
  all.source = "grown by Meridian";
  all.trees = forest->standing();
  writeTreeSurvey(all, out);
  std::printf("%zu trees\n", all.trees.size());
}

void writeTreeCauses(const std::filesystem::path &place, const std::filesystem::path &assets, const std::filesystem::path &out) {
  const std::shared_ptr<const Land> land = Land::open(place, assets, assets / "cooked");
  land->cover();
  const auto start = std::chrono::steady_clock::now();
  const CauseMaps maps = treeCauses(*land);
  std::printf("%u x %u causes in %.2f s\n", maps.width, maps.height, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
  std::ofstream file(out, std::ios::binary);
  const std::array<uint32_t, 3> head{maps.width, maps.height, static_cast<uint32_t>(maps.of.size())};
  file.write("MTCS", 4).write(reinterpret_cast<const char *>(head.data()), sizeof(head)).write(reinterpret_cast<const char *>(&CauseMaps::kSpacing), 4);
  for (const std::vector<float> &map : maps.of) {
    file.write(reinterpret_cast<const char *>(map.data()), static_cast<std::streamsize>(map.size() * sizeof(float)));
  }
  if (!file) {
    throw std::runtime_error("cannot write " + out.string());
  }
}

} // namespace meridian::cook
