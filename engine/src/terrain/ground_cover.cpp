#include <meridian/terrain/ground_cover.h>

#include "land_json.h"
#include "placed_noise.h"

#include <meridian/terrain/place.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>
#include <numeric>

namespace meridian {

using namespace placed;

namespace {

// A layer's scan without its plants and its light, in the colour it is to have.
SurfaceScan cleanOf(const GroundLayer &layer, SurfaceScan scan, Vec3 rockColour) {
  takePlantsOut(scan, layer.plants);
  takeLightOut(scan, layer.light);
  const Vec3 own = layer.colour[1] > 0.0f ? vec(layer.colour) : meanColour(scan.texels);
  if (layer.colour[1] > 0.0f || layer.rockColour > 0.0f) {
    takeColour(scan, blend(own, rockColour, layer.rockColour));
  }
  return scan;
}

// Or what that once made. Count kCleanVersion up with every change to what it makes.
SurfaceScan cleanOnce(const GroundLayer &layer, const std::filesystem::path &path, Vec3 rockColour, const CookStore *cooked) {
  SurfaceScan scan = loadSurfaceScan(path);
  if (cooked == nullptr) {
    return cleanOf(layer, std::move(scan), rockColour);
  }
  constexpr uint32_t kCleanVersion = 1;
  CookKey key("ground-layer", kCleanVersion);
  for (const float number : {layer.plants, layer.light, layer.rockColour, layer.colour[0], layer.colour[1], layer.colour[2], rockColour.x, rockColour.y, rockColour.z, scan.metres}) {
    key.add(number);
  }
  key.add(scan.size).add(std::as_bytes(std::span<const SurfaceTexel>(scan.texels)));
  if (const auto found = cooked->read(key); found && found->size() == scan.texels.size() * sizeof(SurfaceTexel)) {
    std::memcpy(scan.texels.data(), found->data(), found->size());
    return scan;
  }
  scan = cleanOf(layer, std::move(scan), rockColour);
  cooked->write(key, std::as_bytes(std::span<const SurfaceTexel>(scan.texels)));
  return scan;
}

float within(const CauseRange &range, float value) { return smooth(range[0], range[1], value) * (1.0f - smooth(range[2], range[3], value)); }

} // namespace

LandFrame landFrame(const HeightLevels &heights, float x, float z, float cell) {
  constexpr float kBroad = 4.0f, kDegrees = 57.29578f;
  const HeightLevels::Point here = heights.at(x, z, cell), broad = heights.at(x, z, std::max(kBroad, cell));
  LandFrame frame{here.height, here.riseX, here.riseZ, broad.riseX, broad.riseZ, {0, 1, 0}};
  const float steep = std::hypot(broad.riseX, broad.riseZ);
  if (steep > 1e-3f) {
    const float lean = 1.5707963f * smooth(25.0f, 62.0f, std::atan(steep) * kDegrees), side = std::sin(lean) / steep;
    frame.out = {-broad.riseX * side, std::cos(lean), -broad.riseZ * side};
  }
  return frame;
}

GroundRecipe loadGroundRecipe(const std::filesystem::path &path) {
  GroundRecipe recipe = readJson<GroundRecipe>(path);
  checkLayers(recipe.stands, path.string());
  return recipe;
}

GroundCover::GroundCover(const Heightfield &land, const std::filesystem::path &path, const CookStore *cooked)
    : GroundCover(land, loadGroundRecipe(path), loadRockRecipe(path.parent_path() / loadGroundRecipe(path).rock), (path.parent_path() / loadGroundRecipe(path).rock).parent_path(), cooked) {}

GroundCover::GroundCover(const Heightfield &land, GroundRecipe recipe, const RockRecipe &rock, const std::filesystem::path &scans, const CookStore *cooked) : recipe_(std::move(recipe)) {
  if (recipe_.layers.empty() || recipe_.layers.size() > kMost) {
    throw std::runtime_error("a ground needs 1 to 10 layers");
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
  steepness_.resize(heights.size());
  inParallel(static_cast<int>(height_), [&](int j) {
    const auto at = [&](int a, int b) { return heights[static_cast<size_t>(std::clamp(b, 0, static_cast<int>(height_) - 1)) * width_ + std::clamp(a, 0, static_cast<int>(width_) - 1)]; };
    for (int i = 0; i < static_cast<int>(width_); ++i) {
      const float dx = (at(i + 1, j) - at(i - 1, j)) / (2 * spacing_), dz = (at(i, j + 1) - at(i, j - 1)) / (2 * spacing_);
      steepness_[static_cast<size_t>(j) * width_ + i] = std::atan(std::hypot(dx, dz)) * 57.29578f;
    }
  });
  // Where rubble and water run is one long walk over the land: beside it, the scans.
  rock_ = landRock(land, rock, scans, cooked);
  std::future<void> flowing = std::async(std::launch::async, [&] { flowOnce(land, heights, cooked); });
  std::vector<std::future<SurfaceScan>> cleaned;
  for (const GroundLayer &layer : recipe_.layers) {
    cleaned.push_back(std::async(std::launch::async, [&] { return cleanOnce(layer, scans / layer.surface, rock_->meanColour(), cooked); }));
  }
  for (size_t l = 0; l < cleaned.size(); ++l) {
    SurfaceScan scan = cleaned[l].get();
    Layer made{recipe_.layers[l], {}, meanColour(scan.texels), 0.0f, 1.0f};
    std::vector<float> sorted;
    for (size_t i = 0; i < scan.texels.size(); i += 61) {
      sorted.push_back(scan.texels[i].height);
    }
    std::ranges::sort(sorted);
    made.low = sorted[sorted.size() / 100];
    made.middle = sorted[sorted.size() / 2] - made.low;
    made.spread = std::max(0.5f * (sorted[sorted.size() * 84 / 100] - sorted[sorted.size() * 16 / 100]), 1e-4f);
    made.scan = SurfaceLevels(std::move(scan.texels), scan.size, scan.metres);
    layers_.push_back(std::move(made));
  }
  flowing.get();
  altitude_ = std::move(heights);
  plants_ = PlantCoverMap(recipe_.covers, recipe_.habitat, land, water_, width_, height_, spacing_, cooked);
  for (Layer &layer : layers_) {
    layer.covers = plants_.sharesOf(layer.recipe.covers, layer.recipe.surface);
  }
}

void GroundCover::growUnder(const Heightfield &land, const UnderTrees &under, const CookStore *cooked) {
  plants_ = PlantCoverMap(recipe_.covers, recipe_.habitat, land, water_, width_, height_, spacing_, cooked, under);
}

// flow(), or what it once made of the same land and the same recipe. Count kFlowVersion up with
// every change to what flow() or the steepness makes: the store can't know.
void GroundCover::flowOnce(const Heightfield &land, const std::vector<float> &heights, const CookStore *cooked) {
  constexpr uint32_t kFlowVersion = 3;
  CookKey key("land-causes", kFlowVersion);
  if (cooked != nullptr) {
    key.add(land.width).add(land.height).add(land.spacing).add(land.minHeight).add(land.heightScale).add(std::span<const uint16_t>(land.samples));
    for (const float number : {recipe_.rockSteepness[0], recipe_.rockSteepness[1], recipe_.rest[0], recipe_.rest[1], recipe_.streamFrom, recipe_.streamWidth}) {
      key.add(number);
    }
    const std::vector<std::array<float, 8>> beds = rock_->bedTable();
    const std::array<Vec3, 1> mean{rock_->meanColour()};
    key.add(std::as_bytes(std::span(beds))).add(std::as_bytes(std::span(mean))).add(rock_->dip()[0]).add(rock_->dip()[1]);
    if (const auto found = cooked->read(key); found && found->size() == 2 * heights.size() * sizeof(uint32_t)) {
      std::vector<uint32_t> texels(heights.size());
      const size_t half = heights.size() * sizeof(uint32_t);
      std::memcpy(texels.data(), found->data(), half);
      takeCauses(texels);
      fallen_.resize(heights.size());
      std::memcpy(fallen_.data(), found->data() + half, half);
      return;
    }
  }
  flow(heights);
  if (cooked != nullptr) {
    std::vector<uint32_t> both = causeTexels();
    both.insert(both.end(), fallen_.begin(), fallen_.end());
    cooked->write(key, std::as_bytes(std::span<const uint32_t>(both)));
  }
}

// Lets rubble and water run down the land, from the highest place to the lowest: each
// passes on what it doesn't keep to its lower neighbours, more to the steeper way.
void GroundCover::flow(const std::vector<float> &heights) {
  // The land is flooded from its edge, always the lowest place next: each is reached from the
  // one its water leaves by, out of every pit over its lowest rim.
  constexpr uint32_t kLevels = 1u << 19, kNone = ~0u;
  const auto [least, most] = std::ranges::minmax(heights);
  const float perMetre = static_cast<float>(kLevels - 1) / std::max(most - least, 1.0f);
  std::vector<uint32_t> level(heights.size()), next(heights.size(), kNone), leaves(heights.size(), kNone), head(kLevels, kNone), tail(kLevels, kNone), order;
  std::vector<uint8_t> reached(heights.size(), 0);
  inParallel(static_cast<int>(height_), [&](int row) {
    for (size_t k = static_cast<size_t>(row) * width_; k < static_cast<size_t>(row + 1) * width_; ++k) {
      level[k] = static_cast<uint32_t>((heights[k] - least) * perMetre);
    }
  });
  order.reserve(heights.size());
  const auto reach = [&](uint32_t place, uint32_t from, uint32_t atLeast) {
    reached[place] = 1;
    leaves[place] = from;
    const uint32_t l = level[place] = std::max(level[place], atLeast);
    (head[l] == kNone ? head[l] : next[tail[l]]) = place;
    tail[l] = place;
  };
  for (uint32_t k = 0; k < heights.size(); ++k) {
    const uint32_t i = k % width_, row = k / width_;
    if (i == 0 || row == 0 || i == width_ - 1 || row == height_ - 1) {
      reach(k, kNone, 0);
    }
  }
  constexpr std::array<std::array<int, 2>, 8> kAround{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}};
  const auto beside = [&](uint32_t place, size_t n) {
    const int a = static_cast<int>(place % width_) + kAround[n][0], b = static_cast<int>(place / width_) + kAround[n][1];
    return a < 0 || b < 0 || a >= static_cast<int>(width_) || b >= static_cast<int>(height_) ? kNone : static_cast<uint32_t>(b) * width_ + static_cast<uint32_t>(a);
  };
  for (uint32_t l = 0; l < kLevels; ++l) {
    while (head[l] != kNone) {
      const uint32_t place = head[l];
      head[l] = next[place];
      order.push_back(place);
      for (size_t n = 0; n < kAround.size(); ++n) {
        if (const uint32_t to = beside(place, n); to != kNone && !reached[to]) {
          reach(to, place, l);
        }
      }
    }
  }
  next = {};
  std::ranges::reverse(order); // from the highest place down
  std::vector<float> water(heights.size(), 1.0f), rubble(heights.size(), 0.0f);
  debris_.assign(heights.size(), 0.0f);
  water_.assign(heights.size(), 0.0f);
  std::vector<float> run(heights.size(), 1.0f); // all of a place's water one way, for the streams
  // Rubble takes the colour of its rock along: `beds`, that of each place's own; `brought`, that of all that came, times how much.
  std::vector<Vec3> beds(heights.size()), brought(heights.size()), fallen(heights.size());
  inParallel(static_cast<int>(height_), [&](int j) {
    const Vec3 mean = rock_->meanColour();
    for (uint32_t i = 0; i < width_; ++i) {
      const size_t k = static_cast<size_t>(j) * width_ + i;
      const float x = (static_cast<float>(i) - 0.5f * static_cast<float>(width_) + 0.5f) * spacing_, z = (static_cast<float>(j) - 0.5f * static_cast<float>(height_) + 0.5f) * spacing_;
      const Vec3 tint = rock_->band(rock_->bedHeight(x, heights[k], z) + 4.0f, 6.0f).tint;
      beds[k] = {mean.x * tint.x, mean.y * tint.y, mean.z * tint.z};
    }
  });
  for (const uint32_t place : order) {
    const float steep = steepness_[place];
    const float moving = rubble[place] + smooth(recipe_.rockSteepness[0], recipe_.rockSteepness[1], steep);
    const float stays = 0.05f + 0.30f * (1.0f - smooth(recipe_.rest[0], recipe_.rest[1], steep)); // of it, in one cell
    const float kept = steep < recipe_.rockSteepness[0] ? moving * stays : 0.0f;
    debris_[place] = kept;
    constexpr float kOwn = 0.03f; // where next to nothing came by, the ground is of the rock under it
    const Vec3 load = brought[place] + beds[place] * (moving - rubble[place]);
    fallen[place] = (load + beds[place] * kOwn) * (1.0f / (moving + kOwn));
    const Vec3 goesOn = moving > 1e-6f ? load * (1.0f / moving) : beds[place]; // (it grows less by a third a cell: soon too little to divide by)
    const float slope = std::max(std::tan(steep / 57.29578f), 0.02f);
    water_[place] = std::log(water[place] * spacing_ / slope); // the topographic wetness index
    std::array<float, 8> share{}, slides{}; // of its water; of its rubble, which keeps to the steepest ways
    float sum = 0.0f, sliding = 0.0f, steepest = 0.0f;
    uint32_t way = leaves[place];
    for (size_t n = 0; n < kAround.size(); ++n) {
      const uint32_t to = beside(place, n);
      if (to == kNone || level[to] >= level[place]) {
        continue;
      }
      const float fall = static_cast<float>(level[place] - level[to]) / perMetre / (n < 4 ? 1.0f : 1.41421f);
      if (fall > steepest) {
        steepest = fall;
        way = to;
      }
      if (fall > 0.0f) {
        share[n] = std::pow(fall, 1.3f);
        sum += share[n];
        slides[n] = fall * fall * fall * fall * fall;
        sliding += slides[n];
      }
    }
    if (way == kNone) {
      continue; // off the map
    }
    run[way] += run[place];
    if (sum <= 0.0f) { // out of a pit
      water[way] += water[place];
      rubble[way] += moving - kept;
      brought[way] = brought[way] + goesOn * (moving - kept);
      continue;
    }
    for (size_t n = 0; n < kAround.size(); ++n) {
      if (share[n] > 0.0f) {
        const uint32_t to = beside(place, n);
        water[to] += water[place] * share[n] / sum;
        const float slid = (moving - kept) * slides[n] / sliding;
        rubble[to] += slid;
        brought[to] = brought[to] + goesOn * slid;
      }
    }
  }
  // Streams are as wide as what they drain makes them.
  stream_.assign(heights.size(), 0.0f);
  const float squareKm = spacing_ * spacing_ * 1e-6f;
  for (const uint32_t place : order) {
    const float drains = run[place] * squareKm;
    if (drains < recipe_.streamFrom) {
      continue;
    }
    const float half = std::max(0.5f * recipe_.streamWidth * std::pow(drains, 0.42f), 0.6f * spacing_);
    const int far = static_cast<int>(2.0f * half / spacing_) + 1;
    const int i = static_cast<int>(place % width_), j = static_cast<int>(place / width_);
    for (int b = std::max(j - far, 0); b <= std::min(j + far, static_cast<int>(height_) - 1); ++b) {
      for (int a = std::max(i - far, 0); a <= std::min(i + far, static_cast<int>(width_) - 1); ++a) {
        const float away = spacing_ * std::hypot(static_cast<float>(a - i), static_cast<float>(b - j));
        float &there = stream_[static_cast<size_t>(b) * width_ + static_cast<size_t>(a)];
        there = std::max(there, clamp01((2.0f - away / half) / 1.5f));
      }
    }
  }
  // As shares, smoothed over a few cells: nothing ends at a cell's edge.
  const auto settle = [&](std::vector<float> &map, float sharp, auto &&share) {
    std::vector<float> out(map.size());
    inParallel(static_cast<int>(height_), [&](int j) {
      for (int i = 0; i < static_cast<int>(width_); ++i) {
        float sum = 0.0f, weights = 0.0f;
        for (int b = -2; b <= 2; ++b) {
          for (int a = -2; a <= 2; ++a) {
            const int x = std::clamp(i + a, 0, static_cast<int>(width_) - 1), y = std::clamp(j + b, 0, static_cast<int>(height_) - 1);
            const float w = std::exp(-sharp * static_cast<float>(a * a + b * b));
            sum += w * share(map[static_cast<size_t>(y) * width_ + x]);
            weights += w;
          }
        }
        out[static_cast<size_t>(j) * width_ + i] = sum / weights;
      }
    });
    map = std::move(out);
  };
  fallen_.resize(heights.size());
  inParallel(static_cast<int>(height_), [&](int j) {
    for (int i = 0; i < static_cast<int>(width_); ++i) {
      Vec3 sum{};
      float weights = 0.0f;
      for (int b = -1; b <= 1; ++b) {
        for (int a = -1; a <= 1; ++a) {
          const int x = std::clamp(i + a, 0, static_cast<int>(width_) - 1), y = std::clamp(j + b, 0, static_cast<int>(height_) - 1);
          const float w = std::exp(-0.7f * static_cast<float>(a * a + b * b));
          sum = sum + fallen[static_cast<size_t>(y) * width_ + x] * w;
          weights += w;
        }
      }
      fallen_[static_cast<size_t>(j) * width_ + i] = packRockColour(sum * (1.0f / weights), 0.0f);
    }
  });
  settle(debris_, 1.1f, [](float kept) { return 1.0f - std::exp(-kept / 0.35f); });
  settle(water_, 0.4f, [](float index) { return smooth(5.0f, 11.0f, index); });
  settle(stream_, 0.4f, [](float near) { return near; });
  // The GPU has them in 256 steps: the same here.
  for (std::vector<float> *map : {&debris_, &water_, &stream_}) {
    inParallel(static_cast<int>(height_), [&](int j) {
      for (size_t k = static_cast<size_t>(j) * width_; k < static_cast<size_t>(j + 1) * width_; ++k) {
        (*map)[k] = std::round(clamp01((*map)[k]) * 255.0f) / 255.0f;
      }
    });
  }
  for (float &steep : steepness_) {
    steep = std::round(steep * (255.0f / 90.0f)) * (90.0f / 255.0f);
  }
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
  return {bilinear(steepness_, x, z), bilinear(debris_, x, z), bilinear(water_, x, z), bilinear(stream_, x, z), bilinear(altitude_, x, z)};
}

float GroundCover::bareAt(float steepness, float x, float z, float cell) const {
  return smooth(recipe_.rockSteepness[0], recipe_.rockSteepness[1], steepness + 3.0f * layersTo(x, z, 0.17f, 302, 3, cell)); // its own relief makes the rim
}

// Domes side by side, each of its own size, the highest there seen: 1 on top of the largest, 0 in the creases where they
// meet. Its mean from where they are too small to see. cushionAt() in land_make.glsl.
static float cushionAt(float x, float z, float wide, float cell) {
  const float u = x / wide, v = z / wide;
  const int i = static_cast<int>(std::floor(u)), j = static_cast<int>(std::floor(v));
  float high = 0.0f;
  for (int b = -1; b <= 1; ++b) {
    for (int a = -1; a <= 1; ++a) {
      const uint32_t id = mixKeys(static_cast<uint32_t>(i + a), static_cast<uint32_t>(j + b), 331);
      const float du = u - (static_cast<float>(i + a) + 0.15f + 0.7f * chance(id, 1)), dv = v - (static_cast<float>(j + b) + 0.15f + 0.7f * chance(id, 2));
      const float reach = 0.55f + 0.4f * chance(id, 3), q = std::max(1.0f - (du * du + dv * dv) / (reach * reach), 0.0f);
      high = std::max(high, (0.5f + 0.5f * chance(id, 4)) * q * (1.5f - 0.5f * q));
    }
  }
  return std::lerp(high, 0.45f, smooth(0.15f, 0.5f, cell / wide));
}

std::array<float, GroundCover::kMost + 1> GroundCover::shares(const Causes &c, const PlantCoverMap::Here &plants, float bare, float x, float z, float cell) const {
  // Nothing on land ends along a line: tongues, then patches, then a ragged rim.
  const float tongues = layersTo(x, z, 0.026f, 301, 3, cell), patches = layersTo(x, z, 0.17f, 302, 3, cell), rim = layersTo(x, z, 1.3f, 303, 2, cell);
  const float steepness = c.steepness + 3.0f * patches + 1.5f * rim, debris = c.debris + 0.14f * tongues + 0.12f * patches + 0.05f * rim;
  const float water = c.water + 0.08f * tongues + 0.05f * patches, altitude = c.altitude + 60.0f * tongues, stream = c.stream + 0.10f * patches + 0.06f * rim;
  std::array<float, kMost + 1> out{};
  float left = 1.0f;
  out[kMost] = bare;
  left -= bare;
  for (size_t i = layers_.size(); i-- > 0;) {
    const GroundLayer &r = layers_[i].recipe;
    const float share = i == 0 ? 1.0f : within(r.steepness, steepness) * within(r.debris, debris) * within(r.water, water) * within(r.stream, stream) * within(r.altitude, altitude) * (layers_[i].grows() ? plants.times(layers_[i].covers) : 1.0f);
    out[i] = left * share;
    left -= out[i];
  }
  return out;
}

// The bare rock at a place of the land. A face looks one of eight ways and has its cracks and
// blocks by that; where the land turns from one to the next both are there, and where one goes
// under the other is an edge, as rock has.
RockPoint GroundCover::rockAt(float x, float z, const HeightLevels &heights, const LandFrame &frame, float cell, RockFace::Memory &memory) const {
  constexpr float kWays = 8.0f;
  const HeightLevels::Point wide = heights.at(x, z, std::max(8.0f, cell));
  const float turn = std::atan2(-wide.riseZ, -wide.riseX) / 6.2831853f * kWays, way = std::floor(turn + 0.5f), beside = turn - way;
  const float run = 1.0f / std::clamp(std::hypot(frame.broadX, frame.broadZ), 0.8f, 8.0f);
  const std::array<float, 2> dip = rock_->dip();
  RockPoint best;
  best.depth = -1e9f;
  for (int k = 0; k < (std::abs(beside) > 0.34f ? 2 : 1); ++k) {
    const float angle = (way + (k == 0 ? 0.0f : std::copysign(1.0f, beside))) / kWays * 6.2831853f, ox = std::cos(angle), oz = std::sin(angle), ax = oz, az = -ox;
    const RockFace::Tilt tilt{dip[0] * ax + dip[1] * az, (dip[0] * ox + dip[1] * oz) * (x * ox + z * oz), run};
    RockPoint p = rock_->at(x * ax + z * az, frame.land, tilt, cell, memory);
    const float under = k == 0 ? 0.0f : 3.0f * smooth(0.5f, 0.68f, 1.0f - std::abs(beside));
    p.depth -= under;
    p.broad -= under;
    if (p.depth > best.depth) {
      best = p;
    }
  }
  best.depth -= rock_->meanDepth();
  best.broad -= rock_->meanDepth();
  return best;
}

// Soil lies on the rock's large forms, ever thinner the barer it is: it fills corners, and leaves
// edges. Where there is hardly any rock it lies as it would by itself (`open`). It ends within a few
// metres and in lobes (`lobes`, about -1 to 1): sinking slowly it would leave the edge of every
// bed standing out of it as a long thin tongue, one over the other like a comb. As in land_make.glsl.
namespace {
float soilOver(float open, float broad, float bare, float lobes) {
  const float on = broad + 2.2f * (1.0f - smooth(0.0f, 0.45f, bare)) + 0.35f - 1.25f * smooth(0.40f, 0.95f, bare) + 0.9f * lobes * smooth(0.05f, 0.30f, bare) * (1.0f - smooth(0.60f, 0.95f, bare));
  constexpr float kRound = 0.25f;
  const float h = std::clamp(0.5f + 0.5f * (on - open) / kRound, 0.0f, 1.0f);
  return std::lerp(on, open, h) - kRound * h * (1.0f - h);
}
// Rock breaks at its cracks: towards where it goes under, ever more of its blocks have fallen. m
float brokenOff(float loose, float bare) { return 1.1f * (1.0f - smooth(0.45f, 0.95f, bare)) * clamp01((loose - 0.35f) / 0.65f); }
} // namespace

Vec3 GroundCover::fallen(float x, float z) const {
  const float u = std::clamp(x / spacing_ + 0.5f * static_cast<float>(width_) - 0.5f, 0.0f, static_cast<float>(width_) - 1.001f);
  const float v = std::clamp(z / spacing_ + 0.5f * static_cast<float>(height_) - 0.5f, 0.0f, static_cast<float>(height_) - 1.001f);
  const auto i = static_cast<size_t>(u), j = static_cast<size_t>(v);
  const float a = u - static_cast<float>(i), b = v - static_cast<float>(j);
  Vec3 sum{};
  for (size_t k = 0; k < 4; ++k) {
    const uint32_t c = fallen_[(j + (k >> 1)) * width_ + i + (k & 1)];
    const Vec3 root{static_cast<float>(c & 255u) / 255.0f, static_cast<float>(c >> 8 & 255u) / 255.0f, static_cast<float>(c >> 16 & 255u) / 255.0f};
    sum = sum + Vec3{root.x * root.x, root.y * root.y, root.z * root.z} * (((k & 1) == 0 ? 1.0f - a : a) * ((k >> 1) == 0 ? 1.0f - b : b));
  }
  return sum;
}

// Rubble and what it crumbles to have the colour of the rock they come from, further up; how
// light and dark it is comes from both: its own colour is as it lies under rock of the mean
// colour, and pale rock leaves pale rubble. weathered() in land_make.glsl.
Vec3 GroundCover::weathered(Vec3 colour, float x, float z, float debris, float bare, float ofBeds) const {
  const float much = std::max(0.8f * smooth(0.02f, 0.4f, debris + 0.7f * bare), 0.95f * ofBeds);
  if (!rock_ || much <= 0.0f) {
    return colour;
  }
  const Vec3 mean = rock_->meanColour(), stone = fallen(x, z), light{0.2126f, 0.7152f, 0.0722f};
  return blend(colour, stone * (dot(colour, light) / std::max(dot(mean, light), 1e-4f)), much);
}

GroundPoint GroundCover::at(float x, float z, const HeightLevels &heights, const LandFrame &frame, float cell, RockFace::Memory &memory) const {
  Causes c = causes(x, z);
  c.altitude = frame.land;
  const float bare = bareAt(0.3f * c.steepness + 0.7f * std::atan(std::hypot(frame.broadX, frame.broadZ)) * 57.29578f, x, z, cell);
  const PlantCoverMap::Here plants = plants_.at(x, z);
  std::array<float, kMost + 1> share = shares(c, plants, bare, x, z, cell);
  if (bare > 0.98f) { // nothing else shows
    const RockPoint rock = rockAt(x, z, heights, frame, cell, memory);
    return {rock.depth, rock.colour, rock.shade};
  }
  for (size_t l = 0; l < layers_.size(); ++l) { // of the soil alone
    share[l] /= 1.0f - bare;
  }
  struct Candidate {
    float score, height, shade, ofBeds;
    Vec3 colour;
  };
  std::array<Candidate, 3 * kMost> all;
  size_t count = 0;
  const float broad = 1.0f + 0.12f * layersTo(x, z, 0.45f, 305, 3, cell);
  // Laid along the slope, not thrown on it from above: grains keep their shape.
  const float rises = std::hypot(frame.broadX, frame.broadZ), longer = std::min(std::sqrt(1.0f + rises * rises), 3.0f) - 1.0f, upX = frame.broadX / std::max(rises, 1e-4f), upZ = frame.broadZ / std::max(rises, 1e-4f);
  float best = -1e9f;
  std::array<float, kMost + 1> left = share;
  // Coarse soil lies higher over its low points than turf over its own. They meet on one level, that of all of them by their
  // shares, and only grains rise over it: a clod among grass is no post.
  float flat = 1e-4f, level = 0.0f, shared = 1e-4f; // the most any has that doesn't grow in cushions; m
  for (size_t l = 0; l < layers_.size(); ++l) {
    flat = layers_[l].recipe.cushions[0] > 0.0f ? flat : std::max(flat, share[l]);
    level += share[l] * layers_[l].middle * layers_[l].recipe.relief;
    shared += share[l];
  }
  level /= shared;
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
    float raised = 0.0f, stands = 0.0f; // m; and how much that lets it win: between cushions the others show
    if (layer.recipe.cushions[0] > 0.0f) {
      const float cushion = cushionAt(x, z, layer.recipe.cushions[0], cell);
      stands = 4.0f * (cushion - 0.45f);
      raised = cushion * layer.recipe.cushions[1] * smooth(-1.0f, 3.0f, 5.0f * std::log(share[l] / flat) + stands); // they thin out towards what lies beside them
    }
    for (const Piece &p : near) {
      if (p.away > near[0].away + 0.45f) {
        continue; // no grain is high enough to win from there
      }
      const uint32_t id = p.id & 0x7fffffu;
      const float turn = 6.2831853f * chance(id, 3), co = std::cos(turn), si = std::sin(turn), up = ((x - p.x) * upX + (z - p.z) * upZ) * longer, dx = x - p.x + up * upX, dz = z - p.z + up * upZ;
      const SurfaceTexel t = layer.scan.at((chance(id, 4) + 4.0f) * layer.scan.metres() + dx * co - dz * si, (chance(id, 5) + 4.0f) * layer.scan.metres() + dx * si + dz * co, cell);
      Candidate &out = all[count++];
      const float grain = std::clamp((t.height - layer.low) / layer.spread, -1.0f, 6.0f);
      out.height = std::max(level + (std::max(t.height - layer.low, 0.0f) - layer.middle) * layer.recipe.relief, 0.0f) + raised;
      out.colour = Vec3{t.r, t.g, t.b} * wet;
      if (layer.grows()) {
        out.colour = times(out.colour, plants.tint);
      }
      out.shade = layer.recipe.rockColour;
      out.ofBeds = layer.recipe.ofBeds;
      out.score = grain - 9.0f * (p.away - near[0].away) + 5.0f * std::log(share[l]) + stands;
      best = std::max(best, out.score);
    }
  }
  GroundPoint out;
  float sum = 0.0f, ofBeds = 0.0f;
  for (size_t k = 0; k < count; ++k) {
    const float w = std::max(0.0f, 1.0f - (best - all[k].score) / 0.6f);
    sum += w;
    out.height += w * all[k].height;
    out.shade += w * all[k].shade;
    ofBeds += w * all[k].ofBeds;
    out.colour = out.colour + all[k].colour * w;
  }
  const float by = 1.0f / sum;
  out.shade *= by;
  out.colour = out.colour * by;
  // Low swells between the land's samples and the grains.
  const float grains = out.height * by, swell = 0.05f * (1.0f + layersTo(x, z, 0.6f, 306, 3, cell));
  out.height = grains + swell;
  out.colour = weathered(out.colour, x, z, c.debris, bare, ofBeds * by);
  if (bare < 0.02f) {
    return out;
  }
  // Rock comes out of the soil block by block, and soil lies in its joints as long as there is any.
  const RockPoint rock = rockAt(x, z, heights, frame, cell, memory);
  const float stone = rock.depth - 0.8f * (1.0f - bare) - brokenOff(rock.loose, bare), soil = grains + soilOver(swell, rock.broad - 0.8f * (1.0f - bare), bare, layersTo(x, z, 0.11f, 308, 3, cell)) + 0.05f * layersTo(x, z, 2.3f, 307, 5, cell), rim = std::max(0.006f, 0.5f * cell); // where it thins out it is ragged
  const float w = smooth(-rim, rim, stone - soil);
  return {std::lerp(soil, stone, w), blend(out.colour, rock.colour, w), std::lerp(out.shade, rock.shade, w)};
}

// causeTexels() the other way: the same numbers to the last bit, since flow() left them in 256 steps.
void GroundCover::takeCauses(std::span<const uint32_t> texels) {
  for (std::vector<float> *map : {&steepness_, &debris_, &water_, &stream_}) {
    map->resize(texels.size());
  }
  inParallel(static_cast<int>(height_), [&](int j) {
    for (size_t k = static_cast<size_t>(j) * width_; k < static_cast<size_t>(j + 1) * width_; ++k) {
      const auto step = [&](int shift) { return static_cast<float>(texels[k] >> shift & 255u); };
      steepness_[k] = step(0) * (90.0f / 255.0f);
      debris_[k] = step(8) / 255.0f;
      water_[k] = step(16) / 255.0f;
      stream_[k] = step(24) / 255.0f;
    }
  });
}

std::vector<uint32_t> GroundCover::causeTexels() const {
  std::vector<uint32_t> out(steepness_.size());
  inParallel(static_cast<int>(height_), [&](int j) {
    for (size_t k = static_cast<size_t>(j) * width_; k < static_cast<size_t>(j + 1) * width_; ++k) {
      const auto pack = [](float v, float most) { return static_cast<uint32_t>(std::lround(clamp01(v) * most)); };
      out[k] = pack(steepness_[k] / 90.0f, 255.0f) | pack(debris_[k], 255.0f) << 8 | pack(water_[k], 255.0f) << 16 | pack(stream_[k], 255.0f) << 24;
    }
  });
  return out;
}

// Count kFarVersion up with every change to what farColours() makes.
std::vector<uint32_t> GroundCover::farColours(const CookStore *cooked) const {
  if (cooked == nullptr) {
    return farColours();
  }
  constexpr uint32_t kFarVersion = 3;
  CookKey key("land-far-colours", kFarVersion);
  const std::vector<std::array<float, 8>> beds = rock_->bedTable();
  const std::array<Vec3, 1> rock{rock_->meanColour()};
  key.add(width_).add(height_).add(spacing_).add(asJson(recipe_.layers)).add(asJson(recipe_.rockSteepness)).add(asJson(rock_->recipe()));
  key.add(std::as_bytes(std::span(beds))).add(std::as_bytes(std::span(rock))).add(rock_->meanDepth());
  for (const Layer &layer : layers_) {
    key.add(layer.mean.x).add(layer.mean.y).add(layer.mean.z);
  }
  key.add(std::span<const uint32_t>(causeTexels())).add(std::span<const uint32_t>(fallen_)).add(std::as_bytes(std::span<const float>(altitude_)));
  if (plants_) {
    key.add(std::span<const uint32_t>(plants_.texels()));
    for (const PlantCover &cover : plants_.covers()) {
      key.add(cover.name).add(cover.tint[0]).add(cover.tint[1]).add(cover.tint[2]);
    }
  }
  std::vector<uint32_t> out(size_t{width_} * height_);
  if (const auto found = cooked->read(key); found && found->size() == out.size() * sizeof(uint32_t)) {
    std::memcpy(out.data(), found->data(), found->size());
    return out;
  }
  out = farColours();
  cooked->write(key, std::as_bytes(std::span<const uint32_t>(out)));
  return out;
}

std::vector<uint32_t> GroundCover::farColours() const {
  std::vector<uint32_t> out(size_t{width_} * height_);
  inParallel(static_cast<int>(height_), [&](int j) {
    for (uint32_t i = 0; i < width_; ++i) {
      const size_t k = static_cast<size_t>(j) * width_ + i;
      const float x = (static_cast<float>(i) - 0.5f * static_cast<float>(width_) + 0.5f) * spacing_, z = (static_cast<float>(j) - 0.5f * static_cast<float>(height_) + 0.5f) * spacing_;
      const Causes c{steepness_[k], debris_[k], water_[k], stream_[k], altitude_[k]};
      const PlantCoverMap::Here plants = plants_.at(x, z);
      const std::array<float, kMost + 1> share = shares(c, plants, bareAt(c.steepness, x, z, spacing_), x, z, spacing_);
      constexpr float kLeast = 0.01f; // where all is rock, what would lie there: its dust has that colour
      Vec3 colour = layers_.front().mean * kLeast;
      float sum = kLeast, ofBeds = kLeast * layers_.front().recipe.ofBeds;
      for (size_t l = 0; l < layers_.size(); ++l) {
        const Vec3 mean = layers_[l].grows() ? times(layers_[l].mean, plants.tint) : layers_[l].mean;
        colour = colour + mean * (share[l] * std::lerp(1.0f, layers_[l].recipe.damp, c.water));
        sum += share[l];
        ofBeds += share[l] * layers_[l].recipe.ofBeds;
      }
      const float broad = 1.0f + 0.12f * layers(x * 0.45f, z * 0.45f, 305, 3);
      out[k] = packRockColour(weathered(colour * (broad / sum), x, z, c.debris, share[kMost], ofBeds / sum), 2.0f * share[kMost]);
    }
  });
  return out;
}

} // namespace meridian
