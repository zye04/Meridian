#include <meridian/terrain/stands.h>

#include "placed_noise.h"

#include <meridian/core/log.h>

#include <algorithm>
#include <cmath>

namespace meridian {

using namespace placed;

namespace {

constexpr size_t kNone = ~size_t{0};

float suits(const CauseRange &range, float value) { return smooth(range[0], range[1], value) * (1.0f - smooth(range[2], range[3], value)); }

} // namespace

uint32_t Standing::own() const { return static_cast<uint32_t>(placed::chance(key, 12u) * 16777215.0f); } // as the shader rounds it
float Standing::chance(uint32_t which) const { return placed::chance(key, which); }
uint32_t Standing::shape(uint32_t of) const { return std::min(static_cast<uint32_t>(chance(9) * static_cast<float>(of)), of - 1); }

Stands::Stands(std::shared_ptr<const Land> land, std::vector<float> wide) : land_(std::move(land)), cover_(land_->cover()), wide_(std::move(wide)) {
  const std::vector<GroundStand> &kinds = land_->recipe().stands;
  MERIDIAN_ASSERT(wide_.size() == kinds.size(), "%zu widths for %zu kinds", wide_.size(), kinds.size());
  for (const GroundStand &kind : kinds) {
    const auto of = kind.by.empty() ? kinds.end() : std::ranges::find(kinds, kind.by, &GroundStand::name);
    by_.push_back(of == kinds.end() ? kNone : static_cast<size_t>(of - kinds.begin()));
    covers_.push_back(cover_.plants().sharesOf(kind.covers, kind.name));
    buried_.push_back(cover_.plants().sharesOf(kind.buried, kind.name));
  }
  const Heightfield &heights = land_->heights();
  halfX_ = 0.5f * heights.spacing * static_cast<float>(heights.width) - 2.0f;
  halfZ_ = 0.5f * heights.spacing * static_cast<float>(heights.height) - 2.0f;
}

// standIn()
Standing Stands::in(size_t kind, int32_t i, int32_t j) const {
  const GroundStand &k = land_->recipe().stands[kind];
  Standing one{.kind = kind, .i = i, .j = j, .key = mixKeys(static_cast<uint32_t>(i), static_cast<uint32_t>(j), 7001u + static_cast<uint32_t>(k.layer))};
  const float low = k.size[0], high = std::max(k.size[1], k.size[0] * 1.001f);
  one.size = low * std::pow(high / low, std::pow(one.chance(2), 2.2f));
  one.x = (static_cast<float>(i) + 0.05f + 0.9f * one.chance(3)) * k.every;
  one.z = (static_cast<float>(j) + 0.05f + 0.9f * one.chance(4)) * k.every;
  return one;
}

// raggedCauses() and standShare()
float Stands::share(size_t kind, float x, float z, float land) const {
  const GroundStand &k = land_->recipe().stands[kind];
  const GroundCover::Causes c = cover_.causes(x, z);
  const float tongues = layersTo(x, z, 0.026f, 301, 3, 0.0f), patches = layersTo(x, z, 0.17f, 302, 3, 0.0f), rim = layersTo(x, z, 1.3f, 303, 2, 0.0f);
  float much = k.often * suits(k.steepness, c.steepness + (3.0f * patches + 1.5f * rim)) * suits(k.debris, c.debris + (0.14f * tongues + 0.12f * patches + 0.05f * rim)) *
               suits(k.water, c.water + (0.08f * tongues + 0.05f * patches)) * suits(k.stream, c.stream + (0.10f * patches + 0.06f * rim)) * suits(k.altitude, land + 60.0f * tongues);
  if (much > 0.0f && !k.covers.empty()) {
    much *= cover_.plants().at(x, z).times(covers_[kind]);
  }
  if (much > 0.0f && !k.buried.empty()) {
    much *= 1.0f - cover_.plants().at(x, z).shareOf(buried_[kind]);
  }
  if (much > 0.0f && k.clump[1] > 0.0f) {
    much *= std::lerp(1.0f, smooth(-0.05f, 0.35f, layersTo(x, z, 1.0f / k.clump[0], 7100u + static_cast<uint32_t>(k.layer), 3, 0.0f)), k.clump[1]);
  }
  return much;
}

// standsBeside(): whether it lies under a large stone; right beside one.
std::pair<float, float> Stands::beside(size_t kind, float x, float z, float land) const {
  const GroundStand &k = land_->recipe().stands[kind];
  const auto i = static_cast<int32_t>(std::floor(x / k.every - 0.5f)), j = static_cast<int32_t>(std::floor(z / k.every - 0.5f));
  float under = 0.0f, near = 0.0f;
  for (int n = 0; n < 4; ++n) {
    const Standing one = in(kind, i + (n & 1), j + (n >> 1));
    const float away = std::hypot(x - one.x, z - one.z) / (wide_[kind] * one.size), luck = one.chance(1);
    if (luck >= k.often || away > 2.6f || luck >= share(kind, one.x, one.z, land)) {
      continue;
    }
    under = std::max(under, 1.0f - smooth(0.72f, 1.0f, away));
    near = std::max(near, smooth(0.8f, 1.05f, away) * (1.0f - smooth(1.3f, 2.6f, away)));
  }
  return {under, near};
}

std::optional<Standing> Stands::at(size_t kind, int32_t i, int32_t j) const {
  const GroundStand &k = land_->recipe().stands[kind];
  Standing one = in(kind, i, j);
  const float luck = one.chance(1), more = 1.0f + k.beside;
  if (luck >= k.often * more || std::abs(one.x) > halfX_ || std::abs(one.z) > halfZ_) {
    return std::nullopt;
  }
  const float land = land_->levels().at(one.x, one.z, 0.0f).height, much = share(kind, one.x, one.z, land);
  if (luck >= much * more) {
    return std::nullopt;
  }
  if (by_[kind] != kNone) {
    const auto [under, near] = beside(by_[kind], one.x, one.z, land);
    if (luck >= much * (1.0f - under) * (1.0f + k.beside * near)) {
      return std::nullopt;
    }
    one.shelter = near;
  }
  return one;
}

StandPose Stands::pose(const Standing &one, float low, float high, RockFace::Memory &memory) const {
  const GroundStand &k = land_->recipe().stands[one.kind];
  const HeightLevels &heights = land_->levels();
  const LandFrame frame = landFrame(heights, one.x, one.z, 0.0f);
  const Vec3 ground = Vec3{one.x, frame.land, one.z} + frame.out * cover_.at(one.x, one.z, heights, frame, std::clamp(0.25f * one.size, 0.02f, 0.05f), memory).height;
  const auto land = [&](float x, float z) { return heights.at(x, z, 0.0f).height; };
  const float reach = std::max(0.5f * one.size, 0.5f * land_->heights().spacing);
  const Vec3 normal = normalize(Vec3{land(one.x - reach, one.z) - land(one.x + reach, one.z), 2.0f * reach, land(one.x, one.z - reach) - land(one.x, one.z + reach)});
  Vec3 up = normalize(blend(normal, {0, 1, 0}, k.upright));
  // Leans about a level axis.
  const float way = 6.2831853f * one.chance(5), lean = k.tilt * 0.01745329252f * one.chance(6) * one.chance(7);
  const Vec3 axis{std::cos(way), 0, std::sin(way)};
  up = normalize(up * std::cos(lean) + cross(axis, up) * std::sin(lean) + axis * (dot(axis, up) * (1.0f - std::cos(lean))));
  const float yaw = 6.2831853f * one.chance(8);
  StandPose pose;
  pose.up = up;
  pose.right = normalize(cross(up, {std::sin(yaw), 0, std::cos(yaw)}));
  pose.ahead = cross(pose.right, up);
  pose.scale = one.size * (k.uneven > 0.0f ? 1.0f + 0.3f * one.shelter : 1.0f);
  pose.foot = ground - up * (pose.scale * (low + k.sunk * (high - low)));
  return pose;
}

void Stands::within(size_t kind, float west, float north, float east, float south, const std::function<void(const Standing &)> &take) const {
  const float every = land_->recipe().stands[kind].every;
  for (auto j = static_cast<int32_t>(std::floor(north / every)); static_cast<float>(j) * every < south; ++j) {
    for (auto i = static_cast<int32_t>(std::floor(west / every)); static_cast<float>(i) * every < east; ++i) {
      if (const std::optional<Standing> one = at(kind, i, j); one && one->x >= west && one->x < east && one->z >= north && one->z < south) {
        take(*one);
      }
    }
  }
}

} // namespace meridian
