#include <meridian/terrain/rock.h>

#include "land_json.h"
#include "placed_noise.h"

#include <algorithm>
#include <cmath>

namespace meridian {

using namespace placed;

namespace {

// Flat faces about `width` by `height`, each turned its own way, that meet at angles.
float flatFaces(float x, float y, float width, float height, float slope, uint32_t seed) {
  const float u = x / width, v = y / height;
  const int i = static_cast<int>(std::floor(u)), j = static_cast<int>(std::floor(v));
  float highest = -1e9f;
  for (int b = j - 1; b <= j + 1; ++b) {
    for (int a = i - 1; a <= i + 1; ++a) {
      const uint32_t key = mixKeys(static_cast<uint32_t>(a), static_cast<uint32_t>(b), seed);
      const float du = u - static_cast<float>(a) - 0.15f - 0.7f * chance(key, 1);
      const float dv = v - static_cast<float>(b) - 0.15f - 0.7f * chance(key, 2);
      const float beyond = std::max(0.0f, std::sqrt(du * du + dv * dv) - 0.55f);
      highest = std::max(highest, width * slope * (0.5f * chance(key, 3) + (2 * chance(key, 4) - 1) * du +
                                                   0.7f * (2 * chance(key, 5) - 1) * dv - 5 * beyond * beyond));
    }
  }
  return highest;
}

} // namespace

RockRecipe loadRockRecipe(const std::filesystem::path &path) { return readJson<RockRecipe>(path); }

RockFace::RockFace(RockRecipe recipe, const SurfaceScan &scan, float bottom, float top)
    : recipe_(std::move(recipe)), size_(scan.size), metres_(scan.metres) {
  const RockRecipe &r = recipe_;
  const int size = static_cast<int>(size_);
  const auto texelsIn = [&](float metres) { return std::max(1, static_cast<int>(metres / metres_ * static_cast<float>(size))); };
  SurfaceScan bare = scan;
  takePlantsOut(bare, r.plants);
  if (r.colour[1] > 0.0f) {
    takeColour(bare, vec(r.colour));
  }
  std::vector<SurfaceTexel> texels = std::move(bare.texels);
  const size_t count = texels.size();
  mean_ = meridian::meanColour(texels);
  const std::array<float, 3> mean{mean_.x, mean_.y, mean_.z};

  // The scan's broad forms, their edges kept sharp; what is left over is its fine surface.
  std::vector<float> broad(count);
  for (size_t i = 0; i < count; ++i) {
    broad[i] = texels[i].height;
  }
  for (const float step : {0.008f, 0.004f}) {
    std::vector<float> out(count);
    const float reach = static_cast<float>(texelsIn(r.plate));
    inParallel(size, [&](int y) {
      for (int x = 0; x < size; ++x) {
        const float here = broad[static_cast<size_t>(y) * size + x];
        const float turn = 0.1f * static_cast<float>(mixKeys(static_cast<uint32_t>(x), static_cast<uint32_t>(y)) & 63u);
        double total = here, weights = 1.0;
        for (int k = 0; k < 160; ++k) {
          const float share = (static_cast<float>(k) + 0.5f) / 160.0f, d = reach * std::sqrt(share), angle = static_cast<float>(k) * 2.39996f + turn;
          const int sx = (x + static_cast<int>(d * std::cos(angle)) + 4 * size) % size, sy = (y + static_cast<int>(d * std::sin(angle)) + 4 * size) % size;
          const float there = broad[static_cast<size_t>(sy) * size + sx], apart = (there - here) / step;
          const float weight = std::exp(-0.5f * apart * apart - 1.5f * share);
          total += there * weight;
          weights += weight;
        }
        out[static_cast<size_t>(y) * size + x] = static_cast<float>(total / weights);
      }
    });
    broad = std::move(out);
    blurWrapped(broad, size, 2);
  }

  // Its colour with the broad patches evened out: broad colour is the beds' and the weather's.
  std::array<std::vector<float>, 3> patches;
  for (int c = 0; c < 3; ++c) {
    patches[c].resize(count);
    for (size_t i = 0; i < count; ++i) {
      patches[c][i] = (&texels[i].r)[c];
    }
    blurWrapped(patches[c], size, texelsIn(0.1f));
  }
  // What catches the eye (ledges, stains, flecks) is worn seldom.
  std::vector<float> odd(count);
  const float spacing = metres_ / static_cast<float>(size);
  inParallel(size, [&](int y) {
    for (int x = 0; x < size; ++x) {
      const size_t i = static_cast<size_t>(y) * size + x;
      const float right = broad[static_cast<size_t>(y) * size + (x + 6) % size], below = broad[static_cast<size_t>((y + 6) % size) * size + x];
      const float ledge = std::hypot(right - broad[i], below - broad[i]) / (6.0f * spacing);
      SurfaceTexel &t = texels[i];
      float stain = 0.0f;
      for (int c = 0; c < 3; ++c) {
        stain += std::abs(std::log((patches[c][i] + 0.01f) / (mean[c] + 0.01f)));
      }
      const float fleck = std::abs(std::log((t.r + t.g + t.b + 0.02f) / (patches[0][i] + patches[1][i] + patches[2][i] + 0.02f)));
      t.height = std::clamp(t.height - broad[i], r.relief[0], r.relief[1]);
      for (int c = 0; c < 3; ++c) {
        (&t.r)[c] *= std::pow(mean[c] / std::max(patches[c][i], 0.004f), r.evenColour);
      }
      odd[i] = std::min(60.0f * std::max(fleck - 0.45f, 0.0f), 25.0f) + 1.2f * std::min(ledge, 1.5f) + 0.8f * stain +
               0.4f * std::min(std::abs(t.height) / 0.01f, 1.0f);
    }
  });
  constexpr size_t kSide = 2 * size_t{kLoud} + 1;
  loud_.assign(kSide * kSide, 0.0f);
  const size_t each = std::max(size_ / kLoud, 1u);
  const auto coarse = [&](size_t x, size_t y) {
    float sum = 0.0f;
    for (size_t b = 0; b < each; ++b) {
      for (size_t a = 0; a < each; ++a) {
        sum += odd[(y % kLoud * each + b) * size_ + x % kLoud * each + a];
      }
    }
    return sum / static_cast<float>(each * each);
  };
  std::vector<double> above(kSide, 0.0);
  for (size_t y = 0; y + 1 < kSide; ++y) {
    double row = 0.0;
    for (size_t x = 0; x + 1 < kSide; ++x) {
      row += coarse(x, y);
      above[x + 1] += row;
      loud_[(y + 1) * kSide + x + 1] = static_cast<float>(above[x + 1]);
    }
  }
  worn_ = SurfaceLevels(std::move(texels), size_, metres_);

  // The beds, in groups that are massive or thin, set forward or back together.
  float y = bottom, group = 0.0f, groupTop = y;
  bool thin = false, massive = false;
  Vec3 groupTint{1.0f, 1.0f, 1.0f};
  for (uint32_t k = 0; y < top || beds_.size() < 6; ++k) {
    const uint32_t key = mixKeys(k, 7);
    if (y > groupTop) {
      massive = chance(key, 8) < r.massiveShare;
      groupTint = r.groupTints.empty() ? Vec3{1, 1, 1} : vec(r.groupTints[mixKeys(key, 17) % r.groupTints.size()]);
      groupTop = y + (massive ? 3.0f : 1.5f) + 5.0f * chance(key, 9);
      group = group * 0.3f - 0.28f * chance(key, 10) + 0.10f;
    }
    thin = !massive && chance(key, 3) < (thin ? 0.4f * r.thinShare : r.thinShare);
    const auto spread = [&](float median, float width, uint32_t which) { return median * std::exp(width * bell(key, 1, which)); };
    const float thickness = massive ? std::lerp(r.massiveBed[0], r.massiveBed[1], chance(key, 14))
                            : thin  ? std::clamp(spread(r.thinBed, 0.6f, 1), 0.27f * r.thinBed, 3.6f * r.thinBed)
                                    : std::clamp(spread(r.bed, 0.65f, 2), 0.25f * r.bed, 3.5f * r.bed);
    const float back = massive ? 0.02f * chance(key, 5) : thin ? 0.04f + 0.10f * chance(key, 4) : 0.09f * chance(key, 5) * chance(key, 6);
    Vec3 tint = groupTint;
    if (!r.bedTints.empty()) {
      const auto pick = [&](uint32_t which) { return vec(r.bedTints[mixKeys(key, which) % r.bedTints.size()]); };
      tint = times(tint, blend(pick(12), pick(13), 0.6f * chance(key, 11)));
    }
    beds_.push_back({y, thickness, group - back, thin, thin ? tint * 0.8f : tint});
    y += thickness;
  }
  for (size_t i = 1; i < beds_.size(); ++i) {
    beds_[i].tint = blend(beds_[i].tint, beds_[i - 1].tint, 0.5f);
  }
  bandSums_.push_back({});
  for (const Bed &bed : beds_) {
    const std::array<double, 4> &sum = bandSums_.back();
    bandSums_.push_back({sum[0] + bed.thickness * bed.tint.x, sum[1] + bed.thickness * bed.tint.y, sum[2] + bed.thickness * bed.tint.z, sum[3] + bed.thickness * bed.back});
  }
}

std::unique_ptr<RockFace> landRock(const Heightfield &land, const std::filesystem::path &path) {
  RockRecipe recipe = loadRockRecipe(path);
  const SurfaceScan scan = loadSurfaceScan(path.parent_path() / recipe.scan);
  const float tilted = 0.5f * land.spacing * (static_cast<float>(land.width) * std::abs(recipe.dip[0]) + static_cast<float>(land.height) * std::abs(recipe.dip[1]));
  return std::make_unique<RockFace>(std::move(recipe), scan, land.minHeight - tilted - 5.0f, land.minHeight + 65535.0f * land.heightScale + tilted + 5.0f);
}

RockFace::Band RockFace::band(float bedHeight, float half) const {
  const float from = std::clamp(bedHeight - half, bottom(), top() - 0.02f), to = std::clamp(bedHeight + half, from + 0.01f, top());
  const auto upTo = [&](float s) {
    const size_t k = static_cast<size_t>(std::max<ptrdiff_t>(std::upper_bound(beds_.begin(), beds_.end(), s, [](float v, const Bed &b) { return v < b.bottom; }) - beds_.begin(), 1)) - 1;
    const double in = s - beds_[k].bottom;
    std::array<double, 4> sum = bandSums_[k];
    sum[0] += in * beds_[k].tint.x;
    sum[1] += in * beds_[k].tint.y;
    sum[2] += in * beds_[k].tint.z;
    sum[3] += in * beds_[k].back;
    return sum;
  };
  const std::array<double, 4> a = upTo(from), b = upTo(to);
  const double by = 1.0 / (to - from);
  return {{static_cast<float>((b[0] - a[0]) * by), static_cast<float>((b[1] - a[1]) * by), static_cast<float>((b[2] - a[2]) * by)}, static_cast<float>((b[3] - a[3]) * by)};
}

std::vector<std::array<float, 8>> RockFace::bedTable() const {
  std::vector<std::array<float, 8>> out;
  for (const Bed &bed : beds_) {
    out.push_back({bed.bottom, bed.thickness, bed.back, bed.thin ? 1.0f : 0.0f, bed.tint.x, bed.tint.y, bed.tint.z, 0.0f});
  }
  return out;
}

float RockFace::bedEdge(int bed, float x) const {
  const float thinner = std::min(beds_[bed].thickness, beds_[std::max(bed - 1, 0)].thickness), k = static_cast<float>(bed);
  return beds_[bed].bottom + 0.22f * thinner * noise(x * 0.33f, k * 7.3f, 21) + std::min(0.012f, 0.1f * thinner) * layers(x * 3.1f, k * 3.7f, 22, 4);
}

float RockFace::conspicuous(float u, float v, float width, float height) const {
  constexpr uint32_t side = 2 * kLoud + 1;
  constexpr auto size = static_cast<float>(kLoud);
  const float scale = size / metres_;
  const uint32_t x = static_cast<uint32_t>(u * scale) % kLoud, y = static_cast<uint32_t>(v * scale) % kLoud;
  const uint32_t w = std::clamp(static_cast<uint32_t>(width * scale), 1u, kLoud), h = std::clamp(static_cast<uint32_t>(height * scale), 1u, kLoud);
  return (loud_[(y + h) * side + x + w] - loud_[y * side + x + w] - loud_[(y + h) * side + x] + loud_[y * side + x]) / static_cast<float>(w * h);
}

RockPoint RockFace::at(float x, float y, Tilt tilt, float cell, Memory &memory) const {
  const RockRecipe &r = recipe_;
  const auto key = [](int i) { return static_cast<uint32_t>(i); };
  // Which bed: `s` runs across them.
  const float s = y - tilt.there - tilt.along * x - 0.22f * noise(x * 0.09f, 0.5f, 31) - 0.05f * noise(x * 0.41f, 0.5f, 32);
  int k = static_cast<int>(std::upper_bound(beds_.begin(), beds_.end(), s, [](float v, const Bed &b) { return v < b.bottom; }) - beds_.begin()) - 1;
  k = std::clamp(k, 1, static_cast<int>(beds_.size()) - 3);
  if (s < bedEdge(k, x)) {
    --k;
  } else if (s >= bedEdge(k + 1, x)) {
    ++k;
  }
  const Bed &bed = beds_[k];
  const auto bedNumber = static_cast<float>(k);
  const float fromBottom = s - bedEdge(k, x), toTop = bedEdge(k + 1, x) - s;

  // Cracks across a bed, further apart in thick ones, ending at its bottom and top.
  const float apart = bed.thickness >= r.massiveBed[0] ? 1.3f * r.massiveBed[0] : std::clamp(bed.thickness * (1.1f + 1.9f * chance(key(k), 40)), 0.32f, 1.05f);
  const float jagged = 0.018f * layers(s * 5, x * 0.5f, 41 + key(k), 4) + 0.05f * noise(s * 1.7f, bedNumber * 1.7f, 42);
  const auto crack = [&](int i) {
    const uint32_t h = mixKeys(key(i), key(k), 43);
    const float up = s - bed.bottom;
    return (static_cast<float>(i) + 0.5f + 0.47f * (2 * chance(h, 1) - 1)) * apart + (chance(h, 2) - 0.5f) * (chance(h, 5) < 0.3f ? 1.1f : 0.35f) * up +
           r.lean * up + jagged * (0.4f + 1.2f * chance(h, 3));
  };
  const int near = static_cast<int>(std::floor((x - r.lean * (s - bed.bottom)) / apart)) - 1;
  int block = near;
  float left = -1e9f, right = 1e9f;
  for (int i = near - 1; i <= near + 4; ++i) {
    if ((i & 1) != 0 && chance(key(i), key(k), 44) <= 0.62f) {
      continue;
    }
    const float at = crack(i);
    if (at <= x && at > left) {
      left = at;
      block = i;
    }
    if (at > x && at < right) {
      right = at;
    }
  }
  float toLeft = left < -1e8f ? apart : x - left, toRight = right > 1e8f ? apart : right - x;
  uint32_t id = mixKeys(key(block), key(k), 45);
  float openLeft = chance(key(block), key(k), 46), openRight = chance(mixKeys(key(static_cast<int>((x + toRight) * 7)), key(k)), 46);

  // Long cracks through many beds; water has widened some into gullies.
  float gully = 0.0f;
  const int longNear = static_cast<int>(std::floor((x - r.lean * y) / r.longCracks));
  for (int m = longNear - 1; m <= longNear + 1; ++m) {
    const uint32_t h = mixKeys(key(m), 77);
    const auto number = static_cast<float>(m);
    if (noise(y * 0.16f, number * 5.0f, 49) < -0.25f) {
      continue;
    }
    // Its slant wanders instead of adding up over a tall face.
    const float at = (number + 0.5f + 0.4f * (2 * chance(h, 1) - 1)) * r.longCracks + 1.2f * noise(y * 0.09f, number * 4.0f, 47) + r.lean * y + 0.10f * layers(y * 0.9f, number * 3.0f, 48, 5, 0.55f);
    const float from = x - at;
    if (chance(h, 6) < r.gullies) {
      const float wide = (0.35f + 1.1f * chance(h, 7)) * (1.0f + 0.5f * noise(y * 0.35f, number * 2.0f, 110));
      const float in = 1.0f - std::abs(from + 0.10f * noise(y * 1.7f, x, 111)) / wide;
      gully = std::max(gully, in * wide * r.gullyDepth * smooth(-0.35f, 0.2f, noise(y * 0.07f, number * 9.0f, 112)));
    }
    if (from >= 0 && from < toLeft) {
      toLeft = from;
      openLeft = 0.55f + 0.45f * chance(h, 5);
      id = mixKeys(id, key(m), 50);
    } else if (from < 0 && -from < toRight) {
      toRight = -from;
      openRight = 0.55f + 0.45f * chance(h, 5);
    }
  }

  // How broken it is changes over tens of metres: sound rock hides its cracks.
  const float broken = smooth(-0.35f, 0.45f, layers(x * 0.075f, y * 0.11f, 100, 3)), loose = 0.2f + 1.2f * broken;
  openLeft *= 0.25f + 0.85f * broken;
  openRight *= 0.25f + 0.85f * broken;

  // The large forms step a little at the cracks: rock breaks, it doesn't bend.
  const float width = toLeft + toRight, middle = x - toLeft + 0.5f * width, bedMiddle = bed.bottom + 0.5f * bed.thickness;
  const float qx = x - middle, qy = s - bedMiddle;
  const float blockX = (static_cast<float>(block) + 0.5f) * apart, blockY = bedMiddle + tilt.there + tilt.along * blockX;
  const float wx = x + 0.22f * (blockX + r.lean * qy - x) + 0.35f * layers(y * 0.5f, x * 0.1f, 108, 3);
  const float wy = y + 0.22f * (blockY - y) + 0.30f * layers(x * 0.4f, y * 0.1f, 109, 3);
  float z = bed.back - gully;
  for (size_t i = 0; i < r.faces.size(); ++i) {
    z += flatFaces(wx - 0.5f * r.lean * wy, wy, r.faces[i][0], r.faces[i][1], r.faces[i][2], 58 + key(static_cast<int>(i)));
  }
  // The block: a little in or out, a little tilted; some have fallen out, and whole slabs
  // have, along the cracks or freely.
  z += loose * (0.013f * bell(id, 1, 0) + qx * 0.028f * bell(id, 2, 0) + qy * 0.045f * bell(id, 3, 0));
  z -= 0.50f * r.slabs * smooth(0.24f, 0.30f, layers(blockX * 0.10f, bedMiddle * 0.17f, 101, 3) + 0.06f * noise(x * 0.5f, y * 0.5f, 106));
  z -= 0.28f * r.slabs * smooth(0.30f, 0.318f, layers(x * 0.13f, y * 0.19f, 103, 3) + 0.09f * layers(x * 0.9f, y * 1.2f, 102, 5, 0.55f));
  z += 0.06f * layers(x * 0.35f, y * 0.35f, 61, 3) + 0.045f * layers(x * 0.55f, bedNumber * 5.1f, 67, 3) + 0.035f * noise(static_cast<float>(block) * 0.45f + 0.3f, bedNumber * 2.7f, 68);
  const bool gone = !bed.thin && chance(id, 4) < 0.055f * broken;
  z -= gone ? 0.07f + 0.15f * chance(id, 5) : 0.0f;

  // Its broken face: gentle swells, and plates that have come off along the bedding.
  const float bx = x + 50 * chance(id, 6), by = s + 50 * chance(id, 7);
  z += 0.009f * r.roughness * (bed.thin ? 0.5f : 0.5f + chance(id, 8)) * layers(bx * 1.7f, by * 2.3f, 62, 3);
  const float ragged = 0.13f * layers(bx * 7, by * 9, 63, 5, 0.6f);
  for (uint32_t q = 0; q < 3; ++q) {
    const auto n = static_cast<float>(q);
    const float limit = 0.10f + 0.75f * chance(id, 9, q);
    z -= (0.003f + 0.022f * chance(id, 10, q) / (1 + n)) *
         smooth(limit, limit + 0.02f + 0.10f * chance(id, 16, q), layers(bx * (0.55f + 0.5f * n), by * (1.5f + 1.6f * n), 64 + q, 2) + ragged);
  }
  if (!bed.thin && chance(id, 11) < 0.30f) { // a corner broken off
    const float angle = 6.2831853f * chance(id, 12), ux = std::cos(angle), uy = std::sin(angle);
    const float reach = 0.5f * (std::abs(ux) * width + std::abs(uy) * bed.thickness);
    z -= std::max(qx * ux + qy * uy - reach * (0.45f + 0.4f * chance(id, 13)) + 0.07f * ragged, 0.0f) * (0.25f + 0.5f * chance(id, 14));
  }
  if (bed.thin) { // leaves, each with its own rim
    const float q = s * 38 + 0.5f * noise(x * 0.5f, s * 3, 66), n = std::floor(q), e = q - n;
    const auto leaf = [&](float m) {
      return 0.016f * noise(x * (0.8f + 2.5f * chance(key(static_cast<int>(m)), key(k), 69)), m * 3.3f, 66) + 0.007f * layers(x * 6.5f, m * 5.7f, 70, 3);
    };
    z += std::lerp(leaf(n), leaf(n + 1), smooth(0.86f, 1.0f, e)) - 0.004f * (1.0f - smooth(0.0f, 0.16f, e));
  }

  // Its edges: chipped, with pieces broken from the rim; the crack itself from closed to a
  // finger wide, and as deep as `cell` can show.
  const auto edge = [&](float d, float open, uint32_t which, float along) {
    const auto n = static_cast<float>(which);
    const float chip = clamp01(0.5f + 0.8f * noise(along * 3.3f, n * 0.37f, 71));
    const float round = 0.002f + (bed.thin ? 0.012f : 0.045f) * chip * chip * open * open;
    if (d < round) {
      z -= 0.8f * round * (1 - d / round) * (1 - d / round);
    }
    const float gap = 0.018f * open * open * open * clamp01(0.35f + noise(along * 1.6f, n * 0.7f, 72));
    if (gap > 0.0004f) {
      z -= 0.16f * std::min(1.0f, gap / (0.7f * cell)) * (1.0f - smooth(0.5f * gap, 0.5f * gap + std::max(cell, 0.003f), d));
    }
    const float bite = (noise(along * 1.9f, n * 0.91f, 74) + 0.35f * noise(along * 6.1f, n * 0.91f, 75) - 0.28f - 0.25f * (1 - broken)) * 0.16f * std::min(1.0f, 3 * bed.thickness) + 0.05f * ragged;
    if (!bed.thin && bite > 0) {
      z -= (0.008f + 0.05f * chance(which, 76, key(k))) * (1.0f - smooth(bite - 0.012f, bite, d));
    }
  };
  const auto contact = [&](int upper) {
    const bool massive = beds_[upper].thickness >= r.massiveBed[0] && beds_[upper - 1].thickness >= r.massiveBed[0];
    const float open = chance(key(upper), 73) * (massive ? 0.4f : 1.0f) * (0.45f + 0.6f * broken);
    return open < 0.45f ? 0.7f * open : open;
  };
  edge(toLeft, openLeft, key(block) & 1023u, s);
  edge(toRight, openRight, (key(block) & 1023u) ^ 512u, s);
  edge(fromBottom, contact(std::max(k, 1)), key(k), x);
  edge(toTop, contact(k + 1), key(k + 1), x);

  // Colour that is the rock's and its weather's, not the scan's.
  Vec3 tint = bed.tint * ((1 + 0.07f * bell(id, 15, 0)) * (1 + 0.07f * layers(x * 0.5f, s * 13, 81, 3) + 0.20f * layers(x * 0.13f, y * 0.16f, 82, 4)));
  const float wet = r.weather * smooth(-0.05f, 0.6f, noise(x * 0.23f, y * 0.15f, 83) + 0.15f) * smooth(-0.15f, 0.6f, layers(x * 3.1f, y * 0.21f, 84, 4));
  const float pale = r.weather * smooth(0.1f, 0.8f, layers(x * 0.4f + 9, s * 0.8f, 85, 4));
  tint = times(tint, blend({1, 1, 1}, {0.52f, 0.58f, 0.70f}, 0.85f * std::min(wet, 1.0f)));
  tint = times(tint, blend({1, 1, 1}, {1.02f, 1.22f, 1.40f}, 0.5f * std::min(pale, 1.0f)));

  // The block's own piece of the scan, mirrored half the time: of some places picked by
  // chance the calmest, by weights of chance too.
  if (memory.block != id || std::abs(memory.width - width) > 0.06f) {
    float best = 1e9f;
    for (uint32_t c = 0; c < 8; ++c) {
      const float u = chance(id, 21, c) * metres_, v = chance(id, 22, c) * metres_;
      const float loud = conspicuous(u, v, std::min(1.5f * apart, 1.6f), std::min(bed.thickness + 0.1f, 1.4f)) * (0.75f + 0.5f * chance(id, 23, c));
      if (loud < best) {
        best = loud;
        memory.u = u;
        memory.v = v;
      }
    }
    memory.block = id;
    memory.width = width;
  }
  const float across = x - blockX, u = chance(id, 20) < 0.5f ? -across : across + 0.2f, v = bed.bottom + bed.thickness + 0.05f - s;
  const float turn = 0.05f * (chance(id, 24) - 0.5f);
  const SurfaceTexel t = worn_.at(memory.u + u + turn * v, memory.v + v - turn * u, cell);
  return {z + t.height, times({t.r, t.g, t.b}, tint), dot(tint, {0.2126f, 0.7152f, 0.0722f})};
}

RockSheet::RockSheet(const Heightfield &land, const RockWall &wall, std::array<float, 2> steepness) : points_(static_cast<size_t>(kSamples) * kSamples) {
  const float angle = 6.2831853f * static_cast<float>(wall.way) / RockWall::kWays;
  out = {std::cos(angle), 0.0f, std::sin(angle)};
  along = {out.z, 0.0f, -out.x};
  const auto place = [](int block) { return (static_cast<float>(block) + 0.5f) * RockWall::kSize; };
  middle = along * place(wall.along) + out * place(wall.out) + Vec3{0.0f, place(wall.up), 0.0f};
  constexpr float kReach = 0.5f * RockWall::kSize + 12.0f, kStep = 0.5f;
  constexpr int kSteps = static_cast<int>(2 * kReach / kStep);
  const auto from = [](int i) { return static_cast<float>(i - kAround) * kSpacing - 0.5f * RockWall::kSize; };
  std::vector<float> depth(points_.size());
  for (int i = 0; i < kSamples; ++i) {
    std::array<float, kSteps + 1> profile;
    for (int d = 0; d <= kSteps; ++d) {
      const Vec3 p = middle + along * from(i) + out * (static_cast<float>(d) * kStep - kReach);
      profile[static_cast<size_t>(d)] = land.heightAt(p.x, p.z);
    }
    int d = kSteps; // the outermost place as high as y: the higher, the further back
    for (int j = 0; j < kSamples; ++j) {
      const float y = middle.y + from(j);
      while (d > 0 && profile[static_cast<size_t>(d)] < y) {
        --d;
      }
      const float here = profile[static_cast<size_t>(d)], next = d < kSteps ? profile[static_cast<size_t>(d) + 1] : here;
      const float share = here > next ? clamp01((here - y) / (here - next)) : 0.0f;
      depth[static_cast<size_t>(j) * kSamples + i] = (static_cast<float>(d) + share) * kStep - kReach;
    }
  }
  const auto softened = [&](const std::vector<float> &from, float sigma) {
    const int reach = static_cast<int>(std::ceil(2.5f * sigma / kSpacing));
    std::vector<float> weights;
    float sum = 0.0f;
    for (int o = -reach; o <= reach; ++o) {
      const float e = static_cast<float>(o) * kSpacing / sigma;
      sum += weights.emplace_back(std::exp(-0.5f * e * e));
    }
    for (float &w : weights) {
      w /= sum;
    }
    // Along the rows, written as columns; twice, and it lies as before.
    std::vector<float> a = from, b(from.size()), row(static_cast<size_t>(kSamples + 2 * reach));
    for (int pass = 0; pass < 2; ++pass) {
      for (int j = 0; j < kSamples; ++j) {
        const float *line = &a[static_cast<size_t>(j) * kSamples];
        for (int i = 0; i < kSamples + 2 * reach; ++i) {
          row[static_cast<size_t>(i)] = line[std::clamp(i - reach, 0, kSamples - 1)];
        }
        for (int i = 0; i < kSamples; ++i) {
          float value = 0.0f;
          for (size_t o = 0; o < weights.size(); ++o) {
            value += weights[o] * row[static_cast<size_t>(i) + o];
          }
          b[static_cast<size_t>(i) * kSamples + j] = value;
        }
      }
      std::swap(a, b);
    }
    return a;
  };
  const std::vector<float> shape = softened(depth, 0.9f), broad = softened(depth, 1.8f);
  std::vector<float> bare(depth.size());
  const float gentle = 1.0f / std::tan(steepness[0] / 57.29578f), steep = 1.0f / std::tan(steepness[1] / 57.29578f);
  for (int j = 0; j < kSamples; ++j) {
    for (int i = 0; i < kSamples; ++i) {
      const auto at = [&](int a, int b) { return broad[static_cast<size_t>(std::clamp(b, 0, kSamples - 1)) * kSamples + std::clamp(a, 0, kSamples - 1)]; };
      const float run = std::abs(at(i, j + 2) - at(i, j - 2)) / (4 * kSpacing);   // metres out per metre up
      const float turned = std::abs(at(i + 2, j) - at(i - 2, j)) / (4 * kSpacing); // and per metre along
      // Another wall has what looks further aside than this one, another block what lies beyond it.
      const float d = std::abs(at(i, j)) - 0.5f * RockWall::kSize;
      bare[static_cast<size_t>(j) * kSamples + i] = smooth(gentle, steep, run) * smooth(1.5f, 0.95f, turned) * smooth(4.0f, 1.0f, d);
    }
  }
  bare = softened(bare, 0.8f);
  for (size_t i = 0; i < points_.size(); ++i) {
    points_[i] = {shape[i], bare[i]};
  }
}

std::vector<uint32_t> RockSheet::texels() const {
  std::vector<uint32_t> out;
  for (const Point &p : points_) {
    out.push_back(static_cast<uint32_t>(std::lround((std::clamp(p.depth, -64.0f, 64.0f) + 64.0f) / 128.0f * 4194303.0f)) << 10 | static_cast<uint32_t>(std::lround(clamp01(p.bare) * 1023.0f)));
  }
  return out;
}

RockSheet::Point RockSheet::at(float x, float y) const {
  const auto sample = [](float v) { return std::clamp((v + 0.5f * RockWall::kSize) / kSpacing + static_cast<float>(kAround), 1.0f, static_cast<float>(kSamples) - 2.001f); };
  const float u = sample(x), v = sample(y);
  const int i = static_cast<int>(u), j = static_cast<int>(v);
  // Cubic B-splines: neither creases nor steps between the samples.
  const auto weights = [](float t) {
    const float a = 1 - t;
    return std::array<float, 4>{a * a * a / 6, (3 * t * t * t - 6 * t * t + 4) / 6, (3 * a * a * a - 6 * a * a + 4) / 6, t * t * t / 6};
  };
  const std::array<float, 4> wx = weights(u - static_cast<float>(i)), wy = weights(v - static_cast<float>(j));
  Point sum{0.0f, 0.0f};
  for (int b = 0; b < 4; ++b) {
    for (int a = 0; a < 4; ++a) {
      const Point &p = points_[static_cast<size_t>(j + b - 1) * kSamples + i + a - 1];
      sum.depth += wx[a] * wy[b] * p.depth;
      sum.bare += wx[a] * wy[b] * p.bare;
    }
  }
  return sum;
}

} // namespace meridian
