#include "check_stands.h"

#include <meridian/geometry/kind_shape.h>
#include <meridian/terrain/stands.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace meridian::cook {

bool checkStands(const std::filesystem::path &place, const std::filesystem::path &assets, const std::filesystem::path &records, Vec3 eye) {
  const auto land = Land::open(place, assets, assets / "cooked");
  const std::vector<GroundStand> &kinds = land->recipe().stands;
  std::map<std::string, Model> models;
  std::vector<float> wide, extents;
  std::vector<KindShape> shapes;
  for (const GroundStand &kind : kinds) {
    if (!models.contains(kind.models)) {
      models.emplace(kind.models, readGltf(assets / kind.models));
    }
    const KindShape &shape = shapes.emplace_back(measureKind(kind, models.at(kind.models)));
    wide.push_back(shape.radius);
    float extent = 0.0f;
    for (const KindShape::Shape &s : shape.shapes) {
      extent = std::max({extent, 2.0f * s.radius, s.high - s.low});
    }
    extents.push_back(extent);
  }
  // Of every kind what the scene holds, by the number it knows a thing by. That has 24 bits, so two
  // things can share one: where they stand tells them apart.
  constexpr uint32_t kFirst = (1u << 23) + (1u << 22) + (1u << 14), kMeshes = 1u << 14; // kStandBase, kStandMeshes in gpu_types.h
  std::vector<std::unordered_multimap<uint32_t, std::array<float, 12>>> there(kinds.size());
  std::ifstream file(records);
  for (std::string line; std::getline(file, line);) {
    std::istringstream words(line);
    std::string what, skip;
    uint32_t index = 0, own = 0;
    if (!(words >> what >> index >> skip) || what != "stand" || skip != "mask") {
      continue;
    }
    std::array<float, 12> m;
    words >> skip >> skip >> std::hex >> own >> std::dec >> skip >> skip >> skip;
    for (float &v : m) {
      words >> v;
    }
    there.at((index - kFirst) / kMeshes).emplace(own, m);
  }
  const Stands stands(land, wide);
  bool good = true;
  for (size_t k = 0; k < kinds.size(); ++k) {
    if (there[k].empty()) {
      continue;
    }
    // Everything this near is in the scene, wherever the eye looks (land_stands.comp); and nothing
    // of the scene is missed: all squares as far out as it holds any.
    const float near = 12.0f, slack = 2.0f + 2.0f * extents[k] * kinds[k].size[1];
    float reach = near;
    for (const auto &[own, at] : there[k]) {
      reach = std::max(reach, std::hypot(at[3] - eye.x, at[11] - eye.z) + slack);
    }
    const auto same = [&](const Standing &one, const std::array<float, 12> &at) { return std::hypot(one.x - at[3], one.z - at[11]) < 0.3f + 2.0f * extents[k] * one.size; };
    size_t near_ = 0, missing = 0, squares = 0;
    std::unordered_multimap<uint32_t, Standing> cpu;
    const auto start = std::chrono::steady_clock::now();
    stands.within(k, eye.x - reach, eye.z - reach, eye.x + reach, eye.z + reach, [&](const Standing &one) {
      cpu.emplace(one.own(), one);
      if (std::hypot(one.x - eye.x, one.z - eye.z) < near) {
        ++near_;
        const auto [first, last] = there[k].equal_range(one.own());
        missing += std::ranges::any_of(first, last, [&](const auto &its) { return same(one, its.second); }) ? 0 : 1;
      }
    });
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    squares = static_cast<size_t>(4.0 * reach * reach / (kinds[k].every * kinds[k].every));
    size_t strange = 0;
    std::vector<float> off; // m, the corner of its shape's box that is furthest from where it should be
    std::vector<std::vector<std::pair<Vec3, Vec3>>> corners; // some of every mesh's, in its file and as it stands
    const Model &model = models.at(kinds[k].models);
    for (size_t i = 0; i < model.drawItems.size(); ++i) {
      if (kinds[k].only.empty() || std::ranges::find(kinds[k].only, static_cast<int>(i)) != kinds[k].only.end()) {
        const MeshData &data = model.meshes[model.drawItems[i].mesh.index];
        const std::vector<Vec3> stand = asItStands(data, model.drawItems[i].transform);
        auto &some = corners.emplace_back();
        for (size_t v = 0; v < stand.size(); v += std::max<size_t>(stand.size() / 16, 1)) {
          some.emplace_back(data.vertices[v].position, stand[v]);
        }
      }
    }
    RockFace::Memory memory;
    double posing = 0.0;
    for (const auto &[own, at] : there[k]) {
      const auto [first, last] = cpu.equal_range(own);
      const auto found = std::ranges::find_if(first, last, [&](const auto &mine) { return same(mine.second, at); });
      if (found == last) {
        ++strange;
        continue;
      }
      const Standing &one = found->second;
      if (kinds[k].sway > 0.0f || length(Vec3{at[3], at[7], at[11]} - eye) > 100.0f) {
        continue; // the wind bends it; or it stands on the smooth land, as nobody sees that there
      }
      const auto levels = static_cast<size_t>(std::max(kinds[k].levels, 1));
      const size_t which = one.shape(static_cast<uint32_t>(shapes[k].shapes.size()));
      const KindShape::Shape &shape = shapes[k].shapes[which];
      const auto begun = std::chrono::steady_clock::now();
      const StandPose pose = stands.pose(one, shape.low, shape.high, memory);
      posing += std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count();
      // Which of its levels the record shows it doesn't say: the one that fits.
      float best = 1e9f;
      for (size_t level = 0; level < levels; ++level) {
        float worst = 0.0f;
        for (const auto &[p, stand] : corners[which * levels + level]) {
          const Vec3 mine = pose.at(stand);
          const Vec3 its{at[0] * p.x + at[1] * p.y + at[2] * p.z + at[3], at[4] * p.x + at[5] * p.y + at[6] * p.z + at[7], at[8] * p.x + at[9] * p.y + at[10] * p.z + at[11]};
          worst = std::max(worst, length(mine - its));
        }
        best = std::min(best, worst);
      }
      off.push_back(best);
    }
    std::printf("  %-26s %7zu in the scene, %5zu of them not here; %6zu here within %.0f m, %3zu not in the scene; %.2f us a square (%zu)\n", kinds[k].name.c_str(), there[k].size(), strange, near_, static_cast<double>(near),
                missing, 1e6 * seconds / static_cast<double>(std::max<size_t>(squares, 1)), squares);
    if (!off.empty()) {
      std::ranges::sort(off);
      const float most = off[off.size() * 99 / 100];
      std::printf("  %-26s %7zu stand near: off by %.2f mm in the middle, %.2f at 99 of 100, %.2f at most; %.1f us each\n", "", off.size(), 1e3 * static_cast<double>(off[off.size() / 2]), 1e3 * static_cast<double>(most),
                  1e3 * static_cast<double>(off.back()), 1e6 * posing / static_cast<double>(off.size()));
      good = good && !(kinds[k].solid && most > 0.02f);
    }
    if (kinds[k].solid && 10000 * strange > there[k].size()) {
      good = false;
    }
  }
  return good;
}

} // namespace meridian::cook
