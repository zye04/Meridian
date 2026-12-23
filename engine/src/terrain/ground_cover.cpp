#include <meridian/terrain/ground_cover.h>

#include "land_json.h"
#include "placed_noise.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace meridian {

using namespace placed;

namespace {

float within(const CauseRange &range, float value) { return smooth(range[0], range[1], value) * (1.0f - smooth(range[2], range[3], value)); }

} // namespace

GroundRecipe loadGroundRecipe(const std::filesystem::path &path) { return readJson<GroundRecipe>(path); }

GroundCover::GroundCover(const Heightfield &land, const std::filesystem::path &path, std::shared_ptr<const RockFace> rock) : recipe_(loadGroundRecipe(path)), rock_(std::move(rock)) {
  if (recipe_.layers.empty() || recipe_.layers.size() > kMost) {
    throw std::runtime_error(path.string() + ": needs 1 to 8 layers");
  }
  const auto step = static_cast<uint32_t>(std::max(1.0f, std::round(2.0f / land.spacing)));
  width_ = land.width / step;
  height_ = land.height / step;
  spacing_ = land.spacing * static_cast<float>(step);
  std::vector<float> heights(size_t{width_} * height_);
  inParallel(static_cast<int>(height_), [&](int j) {
    for (uint32_t i = 0; i < width_; ++i) {
      float sum = 0.0f;
      for (uint32_t b = 0; b < step; ++b) {
        for (uint32_t a = 0; a < step; ++a) {
          sum += land.sample(int64_t{i} * step + a, int64_t{j} * step + b);
        }
      }
      heights[static_cast<size_t>(j) * width_ + i] = sum / static_cast<float>(step * step);
    }
  });
  for (const GroundLayer &layer : recipe_.layers) {
    SurfaceScan scan = loadSurfaceScan((path.parent_path() / recipe_.rock).parent_path() / layer.surface);
    takePlantsOut(scan, layer.plants);
    takeLightOut(scan, layer.light);
    const Vec3 own = layer.colour[1] > 0.0f ? vec(layer.colour) : meanColour(scan.texels);
    if (layer.colour[1] > 0.0f || layer.rockColour > 0.0f) {
      takeColour(scan, blend(own, rock_->meanColour(), layer.rockColour));
    }
    Layer made{layer, {}, meanColour(scan.texels), 0.0f, 1.0f};
    std::vector<float> sorted;
    for (size_t i = 0; i < scan.texels.size(); i += 61) {
      sorted.push_back(scan.texels[i].height);
    }
    std::ranges::sort(sorted);
    made.low = sorted[sorted.size() / 100];
    made.spread = std::max(0.5f * (sorted[sorted.size() * 84 / 100] - sorted[sorted.size() * 16 / 100]), 1e-4f);
    made.scan = SurfaceLevels(std::move(scan.texels), scan.size, scan.metres);
    layers_.push_back(std::move(made));
  }

  steepness_.resize(heights.size());
  inParallel(static_cast<int>(height_), [&](int j) {
    const auto at = [&](int a, int b) { return heights[static_cast<size_t>(std::clamp(b, 0, static_cast<int>(height_) - 1)) * width_ + std::clamp(a, 0, static_cast<int>(width_) - 1)]; };
    for (int i = 0; i < static_cast<int>(width_); ++i) {
      const float dx = (at(i + 1, j) - at(i - 1, j)) / (2 * spacing_), dz = (at(i, j + 1) - at(i, j - 1)) / (2 * spacing_);
      steepness_[static_cast<size_t>(j) * width_ + i] = std::atan(std::hypot(dx, dz)) * 57.29578f;
    }
  });
  flow(heights);
  altitude_ = std::move(heights);
}

// Lets rubble and water run down the land, from the highest place to the lowest: each
// passes on what it doesn't keep to its lower neighbours, more to the steeper way.
void GroundCover::flow(const std::vector<float> &heights) {
  std::vector<uint32_t> order(heights.size());
  std::iota(order.begin(), order.end(), 0u);
  { // sorted in slices, then merged
    constexpr size_t kSlices = 16;
    const size_t each = order.size() / kSlices + 1;
    const auto higher = [&](uint32_t a, uint32_t b) { return heights[a] > heights[b]; };
    const auto end = [&](size_t s) { return order.begin() + static_cast<ptrdiff_t>(std::min(s * each, order.size())); };
    inParallel(kSlices, [&](int s) { std::sort(end(static_cast<size_t>(s)), end(static_cast<size_t>(s) + 1), higher); });
    for (size_t run = 1; run < kSlices; run *= 2) {
      inParallel(static_cast<int>(kSlices / (2 * run)), [&](int k) {
        const size_t first = static_cast<size_t>(k) * 2 * run;
        std::inplace_merge(end(first), end(first + run), end(first + 2 * run), higher);
      });
    }
  }
  std::vector<float> water(heights.size(), 1.0f), rubble(heights.size(), 0.0f);
  debris_.assign(heights.size(), 0.0f);
  water_.assign(heights.size(), 0.0f);
  constexpr std::array<std::array<int, 2>, 8> kAround{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}};
  for (const uint32_t place : order) {
    const int i = static_cast<int>(place % width_), j = static_cast<int>(place / width_);
    const float steep = steepness_[place];
    const float moving = rubble[place] + smooth(recipe_.rockSteepness[0], recipe_.rockSteepness[1], steep);
    const float stays = 0.05f + 0.30f * (1.0f - smooth(recipe_.rest[0], recipe_.rest[1], steep)); // of it, in one cell
    const float kept = steep < recipe_.rockSteepness[0] ? moving * stays : 0.0f;
    debris_[place] = kept;
    const float slope = std::max(std::tan(steep / 57.29578f), 0.02f);
    water_[place] = std::log(water[place] * spacing_ / slope); // the topographic wetness index
    std::array<float, 8> share{};
    float sum = 0.0f;
    for (size_t n = 0; n < kAround.size(); ++n) {
      const int a = i + kAround[n][0], b = j + kAround[n][1];
      if (a < 0 || b < 0 || a >= static_cast<int>(width_) || b >= static_cast<int>(height_)) {
        continue;
      }
      const float fall = (heights[place] - heights[static_cast<size_t>(b) * width_ + a]) / (n < 4 ? 1.0f : 1.41421f);
      if (fall > 0.0f) {
        share[n] = std::pow(fall, 1.3f);
        sum += share[n];
      }
    }
    if (sum <= 0.0f) {
      continue;
    }
    for (size_t n = 0; n < kAround.size(); ++n) {
      if (share[n] > 0.0f) {
        const size_t to = static_cast<size_t>(j + kAround[n][1]) * width_ + static_cast<size_t>(i + kAround[n][0]);
        water[to] += water[place] * share[n] / sum;
        rubble[to] += (moving - kept) * share[n] / sum;
      }
    }
  }
  // Both as shares, smoothed over a few cells: neither ends at a cell's edge.
  const auto settle = [&](std::vector<float> &map, auto &&share) {
    std::vector<float> out(map.size());
    inParallel(static_cast<int>(height_), [&](int j) {
      for (int i = 0; i < static_cast<int>(width_); ++i) {
        float sum = 0.0f, weights = 0.0f;
        for (int b = -2; b <= 2; ++b) {
          for (int a = -2; a <= 2; ++a) {
            const int x = std::clamp(i + a, 0, static_cast<int>(width_) - 1), y = std::clamp(j + b, 0, static_cast<int>(height_) - 1);
            const float w = std::exp(-0.4f * static_cast<float>(a * a + b * b));
            sum += w * share(map[static_cast<size_t>(y) * width_ + x]);
            weights += w;
          }
        }
        out[static_cast<size_t>(j) * width_ + i] = sum / weights;
      }
    });
    map = std::move(out);
  };
  settle(debris_, [](float kept) { return 1.0f - std::exp(-kept / 0.35f); });
  settle(water_, [](float index) { return smooth(5.0f, 11.0f, index); });
}

float GroundCover::bilinear(const std::vector<float> &map, float x, float z) const {
  const float u = std::clamp(x / spacing_ + 0.5f * static_cast<float>(width_) - 0.5f, 0.0f, static_cast<float>(width_) - 1.001f);
  const float v = std::clamp(z / spacing_ + 0.5f * static_cast<float>(height_) - 0.5f, 0.0f, static_cast<float>(height_) - 1.001f);
  const auto i = static_cast<size_t>(u), j = static_cast<size_t>(v);
  const float a = u - static_cast<float>(i), b = v - static_cast<float>(j);
  const float *p = &map[j * width_ + i];
  return std::lerp(std::lerp(p[0], p[1], a), std::lerp(p[width_], p[width_ + 1], a), b);
}

GroundCover::Causes GroundCover::causes(float x, float z) const {
  return {bilinear(steepness_, x, z), bilinear(debris_, x, z), bilinear(water_, x, z), bilinear(altitude_, x, z)};
}

std::array<float, GroundCover::kMost + 1> GroundCover::shares(const Causes &c, float x, float z) const {
  // Nothing on land ends along a line: tongues, then patches, then a ragged rim.
  const float tongues = layers(x * 0.026f, z * 0.026f, 301, 3), patches = layers(x * 0.17f, z * 0.17f, 302, 3), rim = layers(x * 1.3f, z * 1.3f, 303, 2);
  const float steepness = c.steepness + 3.0f * patches + 1.5f * rim, debris = c.debris + 0.14f * tongues + 0.12f * patches + 0.05f * rim;
  const float water = c.water + 0.08f * tongues + 0.05f * patches, altitude = c.altitude + 60.0f * tongues;
  std::array<float, kMost + 1> out{};
  float left = 1.0f;
  const float rock = smooth(recipe_.rockSteepness[0], recipe_.rockSteepness[1], steepness);
  out[kMost] = rock;
  left -= rock;
  for (size_t i = layers_.size(); i-- > 0;) {
    const GroundLayer &r = layers_[i].recipe;
    const float share = i == 0 ? 1.0f : within(r.steepness, steepness) * within(r.debris, debris) * within(r.water, water) * within(r.altitude, altitude);
    out[i] = left * share;
    left -= out[i];
  }
  return out;
}

GroundPoint GroundCover::at(float x, float z, float altitude, float cell) const {
  Causes c = causes(x, z);
  c.altitude = altitude;
  const std::array<float, kMost + 1> share = shares(c, x, z);
  struct Candidate {
    float score, height, shade;
    Vec3 colour;
  };
  std::array<Candidate, 3 * kMost + 1> all;
  size_t count = 0;
  const float broad = 1.0f + 0.12f * layers(x * 0.45f, z * 0.45f, 305, 3);
  float best = -1e9f;
  std::array<float, kMost + 1> left = share;
  for (int n = 0; n < 4; ++n) { // the four that have most of the place, as in land_make.glsl
    const size_t l = static_cast<size_t>(std::max_element(left.begin(), left.begin() + static_cast<ptrdiff_t>(layers_.size())) - left.begin());
    if (left[l] < 0.02f) {
      break;
    }
    left[l] = 0.0f;
    const Layer &layer = layers_[l];
    const float size = layer.recipe.piece, seed = static_cast<float>(l);
    const float wx = x + 0.12f * size * layers(x * 1.5f / size, z * 1.5f / size, 311, 3), wz = z + 0.12f * size * layers(x * 1.5f / size, z * 1.5f / size, 312, 3);
    const int i = static_cast<int>(std::floor(wx / size)), j = static_cast<int>(std::floor(wz / size));
    struct Piece {
      float away = 1e9f, x = 0, z = 0;
      uint32_t id = 0;
    };
    std::array<Piece, 3> near;
    for (int b = -1; b <= 1; ++b) {
      for (int a = -1; a <= 1; ++a) {
        const uint32_t id = mixKeys(static_cast<uint32_t>(i + a), static_cast<uint32_t>(j + b), 313 + static_cast<uint32_t>(seed)); // land_make.glsl keeps 23 bits of it
        Piece p{0, (static_cast<float>(i + a) + 0.15f + 0.7f * chance(id, 1)) * size, (static_cast<float>(j + b) + 0.15f + 0.7f * chance(id, 2)) * size, id};
        p.away = std::hypot(wx - p.x, wz - p.z) / size;
        for (Piece &n : near) {
          if (p.away < n.away) {
            std::swap(p, n);
          }
        }
      }
    }
    const float wet = std::lerp(1.0f, layer.recipe.damp, c.water) * broad;
    for (const Piece &p : near) {
      if (p.away > near[0].away + 0.45f) {
        continue; // no grain is high enough to win from there
      }
      const uint32_t id = p.id & 0x7fffffu;
      const float turn = 6.2831853f * chance(id, 3), co = std::cos(turn), si = std::sin(turn), dx = x - p.x, dz = z - p.z;
      const SurfaceTexel t = layer.scan.at((chance(id, 4) + 4.0f) * layer.scan.metres() + dx * co - dz * si, (chance(id, 5) + 4.0f) * layer.scan.metres() + dx * si + dz * co, cell);
      Candidate &out = all[count++];
      const float grain = std::clamp((t.height - layer.low) / layer.spread, -1.0f, 6.0f);
      out.height = std::max(t.height - layer.low, 0.0f) * layer.recipe.relief;
      out.colour = Vec3{t.r, t.g, t.b} * wet;
      out.shade = layer.recipe.rockColour;
      out.score = grain - 9.0f * (p.away - near[0].away) + 5.0f * std::log(share[l]);
      best = std::max(best, out.score);
    }
  }
  if (const float bare = share[kMost]; bare >= 0.02f) { // its relief stands in walls of its own (rock.h)
    const SurfaceTexel t = rock_->worn().at(x, z, cell);
    const Vec3 tint = rock_->band(rock_->bedHeight(x, altitude, z), 0.1f + cell).tint;
    all[count++] = {2.0f + 5.0f * std::log(bare), std::max(t.height + 0.02f, 0.0f), dot(tint, {0.2126f, 0.7152f, 0.0722f}), times({t.r, t.g, t.b}, tint) * broad};
    best = std::max(best, all[count - 1].score);
  }
  GroundPoint out;
  float sum = 0.0f;
  for (size_t k = 0; k < count; ++k) {
    const float w = std::max(0.0f, 1.0f - (best - all[k].score) / 0.6f);
    sum += w;
    out.height += w * all[k].height;
    out.shade += w * all[k].shade;
    out.colour = out.colour + all[k].colour * w;
  }
  const float by = 1.0f / sum;
  out.height *= by;
  out.shade *= by;
  out.colour = out.colour * by;
  // Low swells between the land's samples and the grains.
  out.height += 0.05f * (1.0f + layers(x * 0.6f, z * 0.6f, 306, 3));
  return out;
}

std::vector<RockWall> GroundCover::wallsAround(float x, float z, float reach) const {
  std::map<RockWall, int> found;
  const int across = static_cast<int>(reach / spacing_);
  const int ci = static_cast<int>(x / spacing_ + 0.5f * static_cast<float>(width_)), cj = static_cast<int>(z / spacing_ + 0.5f * static_cast<float>(height_));
  for (int j = std::max(cj - across, 2); j <= std::min(cj + across, static_cast<int>(height_) - 3); ++j) {
    for (int i = std::max(ci - across, 2); i <= std::min(ci + across, static_cast<int>(width_) - 3); ++i) {
      const size_t k = static_cast<size_t>(j) * width_ + i;
      if (steepness_[k] < recipe_.rockSteepness[0]) {
        continue;
      }
      const Vec3 at{(static_cast<float>(i) - 0.5f * static_cast<float>(width_) + 0.5f) * spacing_, altitude_[k], (static_cast<float>(j) - 0.5f * static_cast<float>(height_) + 0.5f) * spacing_};
      const float fallX = altitude_[k - 2] - altitude_[k + 2], fallZ = altitude_[k - 2 * width_] - altitude_[k + 2 * width_];
      const int way = static_cast<int>(std::lround(std::atan2(fallZ, fallX) / 6.2831853f * RockWall::kWays) + RockWall::kWays) % RockWall::kWays;
      const float angle = 6.2831853f * static_cast<float>(way) / RockWall::kWays;
      const Vec3 out{std::cos(angle), 0.0f, std::sin(angle)}, along{out.z, 0.0f, -out.x};
      const auto block = [](float v) { return static_cast<int>(std::floor(v / RockWall::kSize)); };
      ++found[{way, block(dot(at, along)), block(at.y), block(dot(at, out))}];
    }
  }
  std::vector<RockWall> walls;
  const auto large = [&](const RockWall &wall) { // m2 of land, seen from above
    const auto it = found.find(wall);
    return it != found.end() && static_cast<float>(it->second) * spacing_ * spacing_ >= 40.0f;
  };
  for (const auto &[wall, cells] : found) {
    // A small one stays where it goes on from a large one, or there would be a hole.
    bool stays = large(wall);
    for (const int step : {-1, 1}) {
      stays = stays || large({wall.way, wall.along + step, wall.up, wall.out}) || large({wall.way, wall.along, wall.up + step, wall.out}) || large({wall.way, wall.along, wall.up, wall.out + step});
    }
    if (stays) {
      walls.push_back(wall);
    }
  }
  return walls;
}

std::vector<uint32_t> GroundCover::causeTexels() const {
  std::vector<uint32_t> out(steepness_.size());
  for (size_t k = 0; k < out.size(); ++k) {
    const auto pack = [](float v, float most) { return static_cast<uint32_t>(std::lround(clamp01(v) * most)); };
    out[k] = pack(steepness_[k] / 90.0f, 1023.0f) | pack(debris_[k], 2047.0f) << 10 | pack(water_[k], 2047.0f) << 21;
  }
  return out;
}

std::vector<uint32_t> GroundCover::farColours() const {
  std::vector<uint32_t> out(size_t{width_} * height_);
  inParallel(static_cast<int>(height_), [&](int j) {
    for (uint32_t i = 0; i < width_; ++i) {
      const size_t k = static_cast<size_t>(j) * width_ + i;
      const float x = (static_cast<float>(i) - 0.5f * static_cast<float>(width_) + 0.5f) * spacing_, z = (static_cast<float>(j) - 0.5f * static_cast<float>(height_) + 0.5f) * spacing_;
      const Causes c{steepness_[k], debris_[k], water_[k], altitude_[k]};
      const std::array<float, kMost + 1> share = shares(c, x, z);
      Vec3 colour;
      float sum = 1e-4f;
      for (size_t l = 0; l < layers_.size(); ++l) {
        colour = colour + layers_[l].mean * (share[l] * std::lerp(1.0f, layers_[l].recipe.damp, c.water));
        sum += share[l];
      }
      const float broad = 1.0f + 0.12f * layers(x * 0.45f, z * 0.45f, 305, 3);
      out[k] = packRockColour(colour * (broad / sum), 2.0f * share[kMost]);
    }
  });
  return out;
}

} // namespace meridian
