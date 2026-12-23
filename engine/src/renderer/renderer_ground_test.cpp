// A speed test for path traced ground (docs/history/designs/2026-12-23-terrain-and-ground.md,
// step 1). It says what detailed ground costs, not how it should look: a patch of
// the terrain around where the camera first stood, as triangles in nested rings that
// grow with distance, with stones, twigs and grass on it, all in the ray tracing
// structures. `ground-test.parts` picks what is there; 0 leaves the renderer as it is.
// Everything stays where it was built: what new ground costs while walking is not in here.
// Bare rock (terrain/rock.h) uses the same records and pieces: made in one go around the
// camera, and again once that rests elsewhere.
#include "pipeline_registry.h"
#include "renderer_impl.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <thread>

namespace meridian {
namespace {

constexpr VkDeviceSize kBlasAlignment = 256;
constexpr VkDeviceSize kBatchScratch = VkDeviceSize{128} << 20;
constexpr VkBufferUsageFlags kInput = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
constexpr VkBufferUsageFlags kBlasUsage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

// Rings: 2 mm cells in the middle, twice as large in each ring; 19 reach 67 km.
constexpr int kRings = 19;
constexpr double kFinestCell = 0.002;
constexpr int kBlock = 32; // cells along a block's side
// Grass and pieces, in metres from the middle.
constexpr double kFineGrass = 3.0, kBlades = 8.0, kClumps = 32.0, kFarClumps = 96.0;
constexpr double kNearPieces = 3.0, kPieces = 32.0;
constexpr int kKinds = 16; // different clumps and stone beds
constexpr uint32_t kOpacityLevel = 6;
constexpr float kFinestRock = 0.002f; // rock's and ground's smallest cell, m
constexpr float kGroundRange = 90.0f; // how far the ground has relief of its own, m
constexpr float kRockRange = 380.0f;  // and rock

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize to) { return (value + to - 1) / to * to; }

struct GroundVertex {
  float x, y, z;
  uint32_t normal;
};

VkAccelerationStructureGeometryKHR groundGeometry(VkDeviceAddress vertices, uint32_t count, VkDeviceAddress indices) {
  VkAccelerationStructureGeometryKHR geometry{};
  geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
  auto &triangles = geometry.geometry.triangles;
  triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
  triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
  triangles.vertexData.deviceAddress = vertices;
  triangles.vertexStride = sizeof(GroundVertex);
  triangles.maxVertex = count - 1;
  triangles.indexType = VK_INDEX_TYPE_UINT32;
  triangles.indexData.deviceAddress = indices;
  return geometry;
}

struct Rng {
  uint64_t state;
  explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 0x1234567ull) {}
  float operator()() {
    state += 0x9E3779B97F4A7C15ull;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return static_cast<float>((z ^ (z >> 31)) >> 40) * 0x1p-24f;
  }
  float in(float a, float b) { return a + (b - a) * (*this)(); }
};

// fromOctahedral's inverse (common.glsl), snorm16 pair.
uint32_t packNormal(Vec3 n) {
  const float sum = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
  float x = n.x / sum, y = n.y / sum;
  if (n.z < 0.0f) {
    const float ox = x;
    x = (1.0f - std::abs(y)) * (ox >= 0.0f ? 1.0f : -1.0f);
    y = (1.0f - std::abs(ox)) * (y >= 0.0f ? 1.0f : -1.0f);
  }
  const auto pack = [](float v) {
    return static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f))));
  };
  return pack(x) | pack(y) << 16;
}

template <typename Work> void inParallel(size_t count, Work &&work) {
  std::atomic<size_t> next = 0;
  std::vector<std::jthread> threads;
  for (unsigned i = 0; i < std::max(2u, std::thread::hardware_concurrency()) - 1; ++i) {
    threads.emplace_back([&] {
      for (size_t k = next++; k < count; k = next++) {
        work(k);
      }
    });
  }
}

double smooth(double a, double b, double x) {
  const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

double latticeNoise(double x, double z, uint32_t seed) {
  const double fx = std::floor(x), fz = std::floor(z);
  const auto i = static_cast<int64_t>(fx), j = static_cast<int64_t>(fz);
  const double u = x - fx, v = z - fz;
  const auto corner = [&](int64_t a, int64_t b, double dx, double dz) {
    uint32_t h = static_cast<uint32_t>(a) * 0x8da6b343u ^ static_cast<uint32_t>(b) * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h = (h ^ (h >> 13)) * 0x5bd1e995u;
    h ^= h >> 15;
    constexpr double k = 6.283185307179586 / 256.0;
    const double angle = (h & 255u) * k;
    return std::cos(angle) * dx + std::sin(angle) * dz;
  };
  const double a = u * u * u * (u * (u * 6 - 15) + 10), b = v * v * v * (v * (v * 6 - 15) + 10);
  const double top = std::lerp(corner(i, j, u, v), corner(i + 1, j, u - 1, v), a);
  const double bottom = std::lerp(corner(i, j + 1, u, v - 1), corner(i + 1, j + 1, u - 1, v - 1), a);
  return std::lerp(top, bottom, b) * 1.5;
}

// The land's height with made-up relief under its 0.5 m samples, as fine as cells of
// `cell` metres can hold. It stands in for soil: the rays should meet that many bumps.
struct Land {
  const Heightfield &field;
  double at(double x, double z, double cell) const {
    const double gx = x / field.spacing + 0.5 * (field.width - 1), gz = z / field.spacing + 0.5 * (field.height - 1);
    const double fx = std::floor(gx), fz = std::floor(gz);
    const auto i = static_cast<int64_t>(fx), j = static_cast<int64_t>(fz);
    const double u = gx - fx, v = gz - fz;
    double h = std::lerp(std::lerp<double>(field.sample(i, j), field.sample(i + 1, j), u),
                         std::lerp<double>(field.sample(i, j + 1), field.sample(i + 1, j + 1), u), v);
    double wave = 1.28, height = 0.022;
    for (uint32_t octave = 0; octave < 9; ++octave, wave *= 0.5, height *= 0.56) {
      const double held = smooth(2.0, 4.0, wave / cell);
      if (held <= 0.0) {
        break;
      }
      h += held * height * latticeNoise(x / wave, z / wave, octave + 1);
    }
    return h;
  }
  Vec3 normal(double x, double z, double cell) const {
    const double e = std::max(cell, 0.01);
    return normalize(Vec3{static_cast<float>((at(x - e, z, cell) - at(x + e, z, cell)) / (2 * e)), 1.0f,
                          static_cast<float>((at(x, z - e, cell) - at(x, z + e, cell)) / (2 * e))});
  }
};

// The place of a small triangle in the order opacity maps are stored in, from its
// middle's barycentrics (the Vulkan specification's space-filling curve).
uint32_t opacityIndex(float u, float v, uint32_t level) {
  const uint32_t n = 1u << level;
  const float fu = u * static_cast<float>(n), fv = v * static_cast<float>(n);
  uint32_t iu = std::min(static_cast<uint32_t>(fu), n - 1), iv = std::min(static_cast<uint32_t>(fv), n - 1);
  const float uf = fu - static_cast<float>(iu), vf = fv - static_cast<float>(iv);
  const uint32_t iuv = iu + iv;
  if (iuv >= n) {
    iu -= iuv - n + 1u;
  }
  uint32_t iw = ~(iu + iv);
  if (uf + vf >= 1.0f && iuv < n - 1u) {
    --iw;
  }
  uint32_t b0 = ~(iu ^ iw) & (n - 1u);
  const uint32_t t = (iu ^ iv) & b0;
  uint32_t f = t;
  f ^= f >> 1u;
  f ^= f >> 2u;
  f ^= f >> 4u;
  f ^= f >> 8u;
  uint32_t b1 = ((f ^ iu) & ~b0) | t;
  const auto spread = [](uint32_t b) {
    b = (b | (b << 8u)) & 0x00ff00ffu;
    b = (b | (b << 4u)) & 0x0f0f0f0fu;
    b = (b | (b << 2u)) & 0x33333333u;
    return (b | (b << 1u)) & 0x55555555u;
  };
  return spread(b0) | (spread(b1) << 1u);
}

// What is made on the CPU: many small meshes in shared arrays.
struct Meshes {
  struct Mesh {
    uint32_t firstVertex, vertices, firstIndex, triangles;
    double x, y, z; // where its own zero lies in the world
  };
  std::vector<GroundVertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<uint32_t> blades; // per vertex: share of the way up (8 bits), the blade's phase (24)
  std::vector<Mesh> meshes;
};

// Puts the parts `make(k, part)` fills together in order.
template <typename Make> Meshes gather(size_t count, Make &&make) {
  std::vector<Meshes> parts(count);
  inParallel(count, [&](size_t k) { make(k, parts[k]); });
  Meshes all;
  for (Meshes &part : parts) {
    for (Meshes::Mesh mesh : part.meshes) {
      mesh.firstVertex += static_cast<uint32_t>(all.vertices.size());
      mesh.firstIndex += static_cast<uint32_t>(all.indices.size());
      all.meshes.push_back(mesh);
    }
    all.vertices.insert(all.vertices.end(), part.vertices.begin(), part.vertices.end());
    all.indices.insert(all.indices.end(), part.indices.begin(), part.indices.end());
    all.blades.insert(all.blades.end(), part.blades.begin(), part.blades.end());
  }
  return all;
}

Meshes makeRings(const Land &land, double cx, double cz, int cells, double planetRadius) {
  struct Place {
    int ring, i, j;
  };
  std::vector<Place> places;
  const int blocks = cells / kBlock;
  for (int ring = 0; ring < kRings; ++ring) {
    for (int j = 0; j < blocks; ++j) {
      for (int i = 0; i < blocks; ++i) {
        const auto inner = [&](int b) { return b >= blocks / 4 && b < blocks - blocks / 4; };
        if (ring == 0 || !inner(i) || !inner(j)) {
          places.push_back({ring, i, j});
        }
      }
    }
  }
  Meshes all = gather(places.size(), [&](size_t k, Meshes &out) {
    const Place p = places[k];
    const double cell = kFinestCell * std::exp2(p.ring);
    const int half = cells / 2, i0 = p.i * kBlock - half, j0 = p.j * kBlock - half;
    const auto cellAt = [&](int i, int j) {
      const double e = static_cast<double>(std::max(std::abs(i), std::abs(j))) / half;
      return cell * (1.0 + (p.ring + 1 < kRings ? smooth(0.75, 1.0, e) : 0.0));
    };
    const auto raw = [&](int i, int j) {
      const double dx = i * cell, dz = j * cell;
      return land.at(cx + dx, cz + dz, cellAt(i, j)) - (dx * dx + dz * dz) / (2.0 * planetRadius);
    };
    // Along a ring's outer edge every other point lies between two of the next ring's.
    const auto height = [&](int i, int j) {
      const bool sideI = std::abs(i) == half, sideJ = std::abs(j) == half;
      if (p.ring + 1 < kRings && sideI && (j & 1)) {
        return 0.5 * (raw(i, j - 1) + raw(i, j + 1));
      }
      if (p.ring + 1 < kRings && sideJ && (i & 1)) {
        return 0.5 * (raw(i - 1, j) + raw(i + 1, j));
      }
      return raw(i, j);
    };
    std::array<double, (kBlock + 3) * (kBlock + 3)> h;
    const auto at = [&](int i, int j) -> double & { return h[(j + 1) * (kBlock + 3) + i + 1]; };
    for (int j = -1; j <= kBlock + 1; ++j) {
      for (int i = -1; i <= kBlock + 1; ++i) {
        const bool inside = i >= 0 && j >= 0 && i <= kBlock && j <= kBlock;
        at(i, j) = inside ? height(i0 + i, j0 + j) : raw(std::clamp(i0 + i, -half, half), std::clamp(j0 + j, -half, half));
      }
    }
    const double y = at(kBlock / 2, kBlock / 2);
    for (int j = 0; j <= kBlock; ++j) {
      for (int i = 0; i <= kBlock; ++i) {
        const Vec3 n = normalize(Vec3{static_cast<float>((at(i - 1, j) - at(i + 1, j)) / (2 * cell)), 1.0f,
                                      static_cast<float>((at(i, j - 1) - at(i, j + 1)) / (2 * cell))});
        out.vertices.push_back({static_cast<float>(i * cell), static_cast<float>(at(i, j) - y),
                                static_cast<float>(j * cell), packNormal(n)});
      }
    }
    out.meshes.push_back({0, (kBlock + 1) * (kBlock + 1), 0, kBlock * kBlock * 2, cx + i0 * cell, y, cz + j0 * cell});
  });
  // One list of triangles serves every block.
  for (uint32_t j = 0; j < kBlock; ++j) {
    for (uint32_t i = 0; i < kBlock; ++i) {
      const uint32_t a = j * (kBlock + 1) + i, b = a + 1, c = a + kBlock + 1, d = c + 1;
      for (uint32_t v : {a, c, b, b, c, d}) {
        all.indices.push_back(v);
      }
    }
  }
  return all;
}

struct GroundCell {
  double x, z; // its lower corner
};
// Cells of `size` whose middles lie between the two distances.
std::vector<GroundCell> cellsBetween(double cx, double cz, double size, double from, double to) {
  std::vector<GroundCell> cells;
  const int n = static_cast<int>(std::ceil(to / size)) + 1;
  for (int j = -n; j < n; ++j) {
    for (int i = -n; i < n; ++i) {
      const double d = std::hypot((i + 0.5) * size, (j + 0.5) * size);
      if (d >= from && d < to) {
        cells.push_back({cx + i * size, cz + j * size});
      }
    }
  }
  return cells;
}

// Blades of grass on 1 m squares: 4096 of 6 triangles near, 1024 of 3 beyond.
Meshes makeBlades(const Land &land, double cx, double cz) {
  std::vector<GroundCell> cells = cellsBetween(cx, cz, 1.0, 0.0, kBlades);
  return gather(cells.size(), [&](size_t k, Meshes &out) {
    const GroundCell cell = cells[k];
    const bool fine = std::hypot(cell.x + 0.5 - cx, cell.z + 0.5 - cz) < kFineGrass;
    const int count = fine ? 4096 : 1024, steps = fine ? 4 : 3;
    Rng rng(k + 7);
    const double y = land.at(cell.x + 0.5, cell.z + 0.5, 0.02);
    for (int b = 0; b < count; ++b) {
      const float x = rng(), z = rng(), tall = rng.in(0.09f, 0.21f), turn = rng.in(0.0f, 6.2832f);
      const float lean = rng.in(0.1f, 0.7f) * tall, wide = (fine ? 0.0015f : 0.003f) * rng.in(0.7f, 1.3f);
      const float ux = std::cos(turn), uz = std::sin(turn);
      const auto root = static_cast<float>(land.at(cell.x + x, cell.z + z, 0.02) - y);
      const auto phase = static_cast<uint32_t>(rng() * 16777215.0f);
      const auto first = static_cast<uint32_t>(out.vertices.size());
      const auto put = [&](float t, float side) {
        const float bend = lean * t * t;
        const Vec3 n = normalize(Vec3{-ux * tall, 2.0f * lean * t, -uz * tall} * -1.0f + Vec3{0.0f, 0.4f * tall, 0.0f});
        out.vertices.push_back({x + ux * bend - uz * side, root + tall * t * (1.0f - 0.25f * t * lean / tall),
                                z + uz * bend + ux * side, packNormal(n)});
        out.blades.push_back(static_cast<uint32_t>(std::lround(t * 255.0f)) | phase << 8);
      };
      const int pairs = fine ? steps : steps - 1;
      for (int s = 0; s < pairs; ++s) {
        const float t = static_cast<float>(s) / static_cast<float>(steps - 1);
        const float w = wide * (1.0f - 0.85f * t * t);
        put(t, -w);
        put(t, w);
      }
      for (int s = 0; s + 1 < pairs; ++s) {
        const uint32_t a = first + 2 * s;
        for (uint32_t v : {a, a + 1, a + 2, a + 2, a + 1, a + 3}) {
          out.indices.push_back(v);
        }
      }
      if (!fine) {
        put(1.0f, 0.0f);
        const uint32_t a = first + 2 * (pairs - 1);
        for (uint32_t v : {a, a + 1, a + 2}) {
          out.indices.push_back(v);
        }
      }
    }
    out.meshes.push_back({0, static_cast<uint32_t>(out.vertices.size()), 0,
                          static_cast<uint32_t>(out.indices.size() / 3), cell.x, y, cell.z});
  });
}

// Upright cards for clumps of grass, two triangles each without shared corners, and
// for every triangle which of its small triangles a blade covers.
Meshes makeClumps(double size, int perClump, float wide, uint64_t seed, std::vector<uint8_t> &opacity) {
  constexpr uint32_t kSmall = 1u << (2 * kOpacityLevel);
  std::vector<std::vector<uint8_t>> maps(kKinds);
  Meshes all = gather(kKinds, [&](size_t k, Meshes &out) {
    Rng rng(seed + k);
    for (int clump = 0; clump < 4; ++clump) {
      const auto step = static_cast<float>(size * 0.5);
      const float mx = (static_cast<float>(clump % 2) + rng.in(0.3f, 0.7f)) * step;
      const float mz = (static_cast<float>(clump / 2) + rng.in(0.3f, 0.7f)) * step;
      const float turn = rng.in(0.0f, 3.1416f);
      for (int card = 0; card < perClump; ++card) {
        const float angle = turn + 3.1416f * (static_cast<float>(card) + rng.in(-0.2f, 0.2f)) / static_cast<float>(perClump);
        const float ux = std::cos(angle), uz = std::sin(angle), tall = rng.in(0.15f, 0.2f), lean = rng.in(-0.07f, 0.07f);
        const float ox = mx + rng.in(-0.2f, 0.2f) * step, oz = mz + rng.in(-0.2f, 0.2f) * step;
        const Vec3 n = normalize(Vec3{-uz, 0.9f, ux});
        const auto first = static_cast<uint32_t>(out.vertices.size());
        // Its corners in the card: right and up from the lower left one.
        const std::array<std::array<float, 2>, 6> corners{{{0, 0}, {1, 0}, {0, 1}, {1, 1}, {0, 1}, {1, 0}}};
        for (uint32_t c = 0; c < 6; ++c) {
          const float a = (corners[c][0] - 0.5f) * wide, t = corners[c][1];
          out.vertices.push_back({ox + ux * a - uz * lean * t, tall * t - 0.01f, oz + uz * a + ux * lean * t, packNormal(n)});
          out.indices.push_back(first + c);
        }
        struct Blade {
          float x, lean, top, half;
        };
        std::vector<Blade> blades;
        for (int b = 0; b < static_cast<int>(wide * 170.0f); ++b) {
          blades.push_back({rng(), rng.in(-0.25f, 0.25f), rng.in(0.45f, 1.0f), 0.0022f * rng.in(0.7f, 1.3f) / wide});
        }
        for (uint32_t half = 0; half < 2; ++half) {
          std::vector<uint8_t> bits(kSmall / 8, 0);
          const uint32_t side = 1u << kOpacityLevel;
          for (uint32_t i = 0; i < side; ++i) {
            for (uint32_t j = 0; i + j < side; ++j) {
              for (int down = 0; down < (i + j + 1 < side ? 2 : 1); ++down) {
                const float third = down ? 2.0f / 3.0f : 1.0f / 3.0f;
                const float u = (static_cast<float>(i) + third) / static_cast<float>(side), v = (static_cast<float>(j) + third) / static_cast<float>(side);
                const auto &A = corners[3 * half], &B = corners[3 * half + 1], &C = corners[3 * half + 2];
                const float x = A[0] + u * (B[0] - A[0]) + v * (C[0] - A[0]), t = A[1] + u * (B[1] - A[1]) + v * (C[1] - A[1]);
                const bool covered = std::ranges::any_of(blades, [&](const Blade &b) {
                  const float up = t / b.top;
                  return up < 1.0f && std::abs(b.x + b.lean * up * up - x) < b.half * (1.15f - up * up);
                });
                if (covered) {
                  const uint32_t index = opacityIndex(u, v, kOpacityLevel);
                  bits[index / 8] |= static_cast<uint8_t>(1u << (index % 8));
                }
              }
            }
          }
          maps[k].insert(maps[k].end(), bits.begin(), bits.end());
        }
      }
    }
    out.meshes.push_back({0, static_cast<uint32_t>(out.vertices.size()), 0, static_cast<uint32_t>(out.indices.size() / 3), 0, 0, 0});
  });
  for (const auto &map : maps) {
    opacity.insert(opacity.end(), map.begin(), map.end());
  }
  return all;
}

// A stone or twig: rings of points around an axis, closed by a point at each end.
void addPiece(Meshes &out, Rng &rng, float x, float y, float z, int sides, int rings) {
  const bool twig = rng() < 0.3f;
  const float size = twig ? 0.004f : 0.006f * std::exp(rng.in(0.0f, 1.5f));
  const float along = twig ? rng.in(0.03f, 0.09f) : size * rng.in(1.0f, 1.5f), flat = twig ? 1.0f : rng.in(0.5f, 0.9f);
  const float turn = rng.in(0.0f, 6.2832f), tilt = rng.in(-0.25f, 0.25f), ux = std::cos(turn), uz = std::sin(turn);
  const auto first = static_cast<uint32_t>(out.vertices.size());
  const auto put = [&](float a, float b, float c) { // along, up, across; in halves of its size
    const float jitter = twig ? 1.0f : rng.in(0.85f, 1.15f);
    const float p = a * along * jitter, q = b * size * flat * jitter + a * along * tilt, r = c * size * jitter;
    out.vertices.push_back({x + ux * p - uz * r, y + q + size * flat * 0.5f, z + uz * p + ux * r,
                            packNormal(normalize(Vec3{ux * a - uz * c, b + 1e-3f, uz * a + ux * c}))});
  };
  put(-1.0f, 0.0f, 0.0f);
  for (int k = 0; k < rings; ++k) {
    const float a = -1.0f + 2.0f * (static_cast<float>(k) + 1.0f) / (static_cast<float>(rings) + 1.0f);
    const float wide = twig ? 1.0f : std::sqrt(1.0f - a * a);
    for (int s = 0; s < sides; ++s) {
      const float angle = 6.2832f * static_cast<float>(s) / static_cast<float>(sides);
      put(a, wide * std::sin(angle), wide * std::cos(angle));
    }
  }
  put(1.0f, 0.0f, 0.0f);
  const auto at = [&](int k, int s) { return first + 1 + static_cast<uint32_t>(k * sides + s % sides); };
  const uint32_t last = first + 1 + static_cast<uint32_t>(rings * sides);
  for (int s = 0; s < sides; ++s) {
    for (uint32_t v : {first, at(0, s), at(0, s + 1), last, at(rings - 1, s + 1), at(rings - 1, s)}) {
      out.indices.push_back(v);
    }
    for (int k = 0; k + 1 < rings; ++k) {
      for (uint32_t v : {at(k, s), at(k + 1, s), at(k, s + 1), at(k, s + 1), at(k + 1, s), at(k + 1, s + 1)}) {
        out.indices.push_back(v);
      }
    }
  }
}

} // namespace

void Renderer::setGroundCover(const std::filesystem::path &path) {
  impl_->groundCover = path;
  impl_->groundSource.reset();
  impl_->rockWalls.clear();
  impl_->cover.reset();
  impl_->groundTest.made &= ~uint32_t{Impl::GroundTest::kRock | Impl::GroundTest::kLand};
}

void Renderer::Impl::destroyLand() {
  for (Buffer *buffer : {&landLook, &landColours, &landBands}) {
    if (buffer->buffer != VK_NULL_HANDLE) {
      destroyBuffer(*buffer);
    }
    *buffer = {};
  }
}

void Renderer::Impl::destroyGroundTest() {
  GroundTest &g = groundTest;
  for (VkAccelerationStructureKHR blas : g.structures) {
    dispatch.destroyAccelerationStructureKHR(blas, nullptr);
  }
  if (g.opacity != VK_NULL_HANDLE) {
    dispatch.destroyMicromapEXT(g.opacity, nullptr);
  }
  for (Buffer &buffer : g.buffers) {
    destroyBuffer(buffer);
  }
  if (g.pipeline != VK_NULL_HANDLE) {
    destroyPipeline(device.device, g.pipeline);
    vkDestroyPipelineLayout(device.device, g.layout, nullptr);
  }
  const uint32_t parts = g.parts;
  const bool on = g.on;
  const std::array<uint32_t, 3> materials = g.materials;
  const float rockAngle = g.rockAngle;
  g = {};
  g.rockAngle = rockAngle;
  g.parts = parts;
  g.on = on;
  g.materials = materials;
}

// Makes everything the test can show, around the camera, once.
void Renderer::Impl::buildGroundTest(Vec3 camera, double radius) {
  GroundTest &g = groundTest;
  check(vkDeviceWaitIdle(device.device), "vkDeviceWaitIdle");
  destroyGroundTest();
  g.built = true;
  g.middle = camera;
  const bool speedTest = (g.parts & GroundTest::kSpeedTest) != 0, rock = (g.parts & GroundTest::kRock) != 0 && !groundCover.empty();
  const bool ground = (g.parts & GroundTest::kLand) != 0 && !groundCover.empty();
  g.made = (speedTest ? GroundTest::kSpeedTest : 0u) | (rock ? GroundTest::kRock : 0u) | (ground ? GroundTest::kLand : 0u);
  if (speedTest && !opacityMaps) {
    throw std::runtime_error("ground test: the GPU driver offers no opacity micromaps");
  }
  const auto start = std::chrono::steady_clock::now();
  const Land land{heightfield};
  // On the coarsest cells' corners nothing is gained: any middle will do.
  const double cx = std::round(camera.x), cz = std::round(camera.z);

  const auto keep = [&](Buffer buffer) {
    g.buffers.push_back(buffer);
    return buffer;
  };
  const auto upload = [&](const void *data, VkDeviceSize bytes, VkBufferUsageFlags usage, VkDeviceSize alignment = 0) {
    if (bytes == 0) { // nothing near enough to be made
      return Buffer{};
    }
    Buffer staging = createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                  VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    std::memcpy(staging.mapped, data, bytes);
    check(vmaFlushAllocation(allocator, staging.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
    Buffer buffer = keep(createBuffer(bytes, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, alignment));
    submitNow([&](VkCommandBuffer cmd) {
      const VkBufferCopy copy{0, 0, bytes};
      vkCmdCopyBuffer(cmd, staging.buffer, buffer.buffer, 1, &copy);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                    VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    });
    destroyBuffer(staging);
    return buffer;
  };

  struct Source {
    VkDeviceAddress vertices, indices;
    uint32_t vertexCount, triangles;
    int32_t opacityFirst; // its first triangle's opacity map; -1: none
  };
  VkMicromapUsageEXT usage{};
  // The structures for `sources`; static ones are shrunk to what they need.
  const auto build = [&](const std::vector<Source> &sources, bool moves, VkDeviceSize &bytesKept) {
    std::vector<VkDeviceAddress> addresses;
    for (size_t next = 0; next < sources.size();) {
      const size_t firstSource = next;
      std::vector<VkAccelerationStructureGeometryKHR> geometries;
      std::vector<VkAccelerationStructureTrianglesOpacityMicromapEXT> maps;
      std::vector<VkMicromapUsageEXT> usages;
      geometries.reserve(1024);
      maps.reserve(1024);
      usages.reserve(1024);
      std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
      std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
      std::vector<VkDeviceSize> offsets, sizes, scratchOffsets;
      VkDeviceSize bytes = 0, scratchBytes = 0;
      while (next < sources.size() && infos.size() < 1024 && (infos.empty() || moves || scratchBytes < kBatchScratch)) {
        const Source &s = sources[next++];
        VkAccelerationStructureGeometryKHR geometry{};
        geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geometry.flags = s.opacityFirst < 0 ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
        auto &triangles = geometry.geometry.triangles;
        triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        triangles.vertexData.deviceAddress = s.vertices;
        triangles.vertexStride = sizeof(GroundVertex);
        triangles.maxVertex = s.vertexCount - 1;
        triangles.indexType = VK_INDEX_TYPE_UINT32;
        triangles.indexData.deviceAddress = s.indices;
        if (s.opacityFirst >= 0) {
          usages.push_back({s.triangles, kOpacityLevel, VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT});
          VkAccelerationStructureTrianglesOpacityMicromapEXT map{};
          map.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT;
          map.indexType = VK_INDEX_TYPE_NONE_KHR;
          map.baseTriangle = static_cast<uint32_t>(s.opacityFirst);
          map.usageCountsCount = 1;
          map.pUsageCounts = &usages.back();
          map.micromap = g.opacity;
          maps.push_back(map);
          triangles.pNext = &maps.back();
        }
        geometries.push_back(geometry);
        VkAccelerationStructureBuildGeometryInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                     (moves ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR
                            : VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR);
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.geometryCount = 1;
        info.pGeometries = &geometries.back();
        VkAccelerationStructureBuildSizesInfoKHR size{};
        size.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        dispatch.getAccelerationStructureBuildSizesKHR(VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &s.triangles, &size);
        offsets.push_back(bytes);
        sizes.push_back(size.accelerationStructureSize);
        scratchOffsets.push_back(scratchBytes);
        bytes = alignUp(bytes + size.accelerationStructureSize, kBlasAlignment);
        scratchBytes = alignUp(scratchBytes + size.buildScratchSize, scratchAlignment);
        if (moves) {
          g.updateScratchOffsets.push_back(g.updateScratchBytes);
          g.updateScratchBytes = alignUp(g.updateScratchBytes + size.updateScratchSize, scratchAlignment);
        }
        infos.push_back(info);
        ranges.push_back({s.triangles, 0, 0, 0});
      }
      const auto count = static_cast<uint32_t>(infos.size());
      const auto createIn = [&](const Buffer &buffer, VkDeviceSize offset, VkDeviceSize size) {
        VkAccelerationStructureCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        info.buffer = buffer.buffer;
        info.offset = offset;
        info.size = size;
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
        check(dispatch.createAccelerationStructureKHR(&info, nullptr, &handle), "vkCreateAccelerationStructureKHR");
        return handle;
      };
      Buffer built = createBuffer(bytes, kBlasUsage, 0);
      Buffer scratch = createBuffer(scratchBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, scratchAlignment);
      std::vector<VkAccelerationStructureKHR> handles;
      std::vector<const VkAccelerationStructureBuildRangeInfoKHR *> rangePointers;
      for (uint32_t i = 0; i < count; ++i) {
        handles.push_back(createIn(built, offsets[i], sizes[i]));
        infos[i].dstAccelerationStructure = handles[i];
        infos[i].scratchData.deviceAddress = scratch.address + scratchOffsets[i];
        rangePointers.push_back(&ranges[i]);
      }
      VkQueryPoolCreateInfo queryInfo{};
      queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
      queryInfo.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
      queryInfo.queryCount = count;
      VkQueryPool query = VK_NULL_HANDLE;
      check(vkCreateQueryPool(device.device, &queryInfo, nullptr, &query), "vkCreateQueryPool");
      const auto built2built = [&](VkCommandBuffer cmd) {
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                      VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
      };
      submitNow([&](VkCommandBuffer cmd) {
        vkCmdResetQueryPool(cmd, query, 0, count);
        dispatch.cmdBuildAccelerationStructuresKHR(cmd, count, infos.data(), rangePointers.data());
        built2built(cmd);
        if (!moves) {
          dispatch.cmdWriteAccelerationStructuresPropertiesKHR(cmd, count, handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, query, 0);
        }
      });
      destroyBuffer(scratch);
      if (!moves) {
        std::vector<VkDeviceSize> compacted(count);
        check(vkGetQueryPoolResults(device.device, query, 0, count, count * sizeof(VkDeviceSize), compacted.data(), sizeof(VkDeviceSize),
                                    VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT), "vkGetQueryPoolResults");
        VkDeviceSize total = 0;
        for (uint32_t i = 0; i < count; ++i) {
          offsets[i] = total;
          total = alignUp(total + compacted[i], kBlasAlignment);
        }
        Buffer kept = createBuffer(total, kBlasUsage, 0);
        std::vector<VkAccelerationStructureKHR> small;
        submitNow([&](VkCommandBuffer cmd) {
          for (uint32_t i = 0; i < count; ++i) {
            small.push_back(createIn(kept, offsets[i], compacted[i]));
            VkCopyAccelerationStructureInfoKHR copy{};
            copy.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
            copy.src = handles[i];
            copy.dst = small[i];
            copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
            dispatch.cmdCopyAccelerationStructureKHR(cmd, &copy);
          }
          built2built(cmd);
        });
        for (VkAccelerationStructureKHR handle : handles) {
          dispatch.destroyAccelerationStructureKHR(handle, nullptr);
        }
        destroyBuffer(built);
        handles = small;
        built = kept;
        bytes = total;
      }
      vkDestroyQueryPool(device.device, query, nullptr);
      bytesKept += bytes;
      keep(built);
      for (uint32_t i = 0; i < count; ++i) {
        VkAccelerationStructureDeviceAddressInfoKHR addressInfo{};
        addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
        addressInfo.accelerationStructure = handles[i];
        addresses.push_back(dispatch.getAccelerationStructureDeviceAddressKHR(&addressInfo));
        g.structures.push_back(handles[i]);
        if (moves) {
          g.moving.push_back({sources[firstSource + i].vertices - 0, sources[firstSource + i].indices, sources[firstSource + i].vertexCount,
                              sources[firstSource + i].triangles, handles[i]});
        }
      }
    }
    return addresses;
  };

  std::vector<GpuGroundPiece> pieces;
  std::vector<VkAccelerationStructureInstanceKHR> records;
  const auto place = [&](uint32_t piece, VkDeviceAddress blas, double x, double y, double z, Vec3 up, int quarter) {
    // The piece's own axes: `up` its second, turned by quarters around it.
    Vec3 right = normalize(Vec3{up.y, -up.x, 0.0f});
    Vec3 ahead = cross(right, up);
    for (int q = 0; q < quarter; ++q) {
      const Vec3 old = right;
      right = ahead * -1.0f;
      ahead = old;
    }
    VkAccelerationStructureInstanceKHR record{};
    const std::array<Vec3, 3> axes{right, up, ahead};
    for (int column = 0; column < 3; ++column) {
      record.transform.matrix[0][column] = axes[column].x;
      record.transform.matrix[1][column] = axes[column].y;
      record.transform.matrix[2][column] = axes[column].z;
    }
    record.transform.matrix[0][3] = static_cast<float>(x);
    record.transform.matrix[1][3] = static_cast<float>(y);
    record.transform.matrix[2][3] = static_cast<float>(z);
    record.instanceCustomIndex = kGroundBase + piece;
    record.mask = kShadowCasterMask | kWholeMask;
    record.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    record.accelerationStructureReference = blas;
    records.push_back(record);
  };
  constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};
  uint64_t triangleTotals[GroundTest::kSections] = {};
  VkDeviceSize blasBytes[GroundTest::kSections] = {};
  const auto section = [&](uint32_t s, const std::function<void()> &fill) {
    g.sections[s].first = static_cast<uint32_t>(records.size());
    fill();
    g.sections[s].count = static_cast<uint32_t>(records.size()) - g.sections[s].first;
  };
  // Meshes that stand where they were made.
  const auto stand = [&](const Meshes &m, uint32_t s, uint32_t kind, uint32_t material, bool oneList, bool moves) {
    const Buffer vertices = upload(m.vertices.data(), m.vertices.size() * sizeof(GroundVertex), kInput);
    const Buffer indices = upload(m.indices.data(), m.indices.size() * sizeof(uint32_t), kInput);
    std::vector<Source> sources;
    for (const Meshes::Mesh &mesh : m.meshes) {
      sources.push_back({vertices.address + mesh.firstVertex * sizeof(GroundVertex),
                         indices.address + (oneList ? 0 : mesh.firstIndex) * sizeof(uint32_t), mesh.vertices, mesh.triangles, -1});
      triangleTotals[s] += mesh.triangles;
    }
    const std::vector<VkDeviceAddress> blas = build(sources, moves, blasBytes[s]);
    if (s == GroundTest::Fine) {
      // Per second the middle, 1 m wide, is new five times over, each ring beyond half as
      // often: 256 and 192 blocks of it. At 90 frames a second:
      const auto count = static_cast<size_t>(std::ceil((256.0 + 192.0) * 5.0 / 1.024 / 90.0));
      VkDeviceSize bytes = 0, scratchBytes = 0;
      std::vector<VkDeviceSize> offsets, sizes;
      for (size_t i = 0; i < count; ++i) {
        const VkAccelerationStructureGeometryKHR geometry = groundGeometry(sources[i].vertices, sources[i].vertexCount, sources[i].indices);
        VkAccelerationStructureBuildGeometryInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        info.geometryCount = 1;
        info.pGeometries = &geometry;
        VkAccelerationStructureBuildSizesInfoKHR size{};
        size.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        dispatch.getAccelerationStructureBuildSizesKHR(VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &sources[i].triangles, &size);
        offsets.push_back(bytes);
        sizes.push_back(size.accelerationStructureSize);
        g.remadeOffsets.push_back(scratchBytes);
        bytes = alignUp(bytes + size.accelerationStructureSize, kBlasAlignment);
        scratchBytes = alignUp(scratchBytes + size.buildScratchSize, scratchAlignment);
      }
      const Buffer storage = keep(createBuffer(bytes, kBlasUsage, 0));
      g.remadeScratch = keep(createBuffer(scratchBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, scratchAlignment));
      for (size_t i = 0; i < count; ++i) {
        VkAccelerationStructureCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        info.buffer = storage.buffer;
        info.offset = offsets[i];
        info.size = sizes[i];
        info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
        check(dispatch.createAccelerationStructureKHR(&info, nullptr, &handle), "vkCreateAccelerationStructureKHR");
        g.structures.push_back(handle);
        g.remade.push_back({sources[i].vertices, sources[i].indices, sources[i].vertexCount, sources[i].triangles, handle});
      }
      std::printf("Ground test: a run newly nears %zu blocks a frame, %zu triangles\n", count, count * kBlock * kBlock * 2);
    }
    if (moves) {
      g.firstMovingPiece = static_cast<uint32_t>(pieces.size());
    }
    for (size_t i = 0; i < sources.size(); ++i) {
      pieces.push_back({sources[i].vertices, sources[i].vertices, sources[i].indices, material, kind});
      const Meshes::Mesh &mesh = m.meshes[i];
      place(static_cast<uint32_t>(pieces.size() - 1), blas[i], mesh.x, mesh.y, mesh.z, kUp, 0);
    }
    return vertices;
  };
  // kKinds meshes, put on every cell in turns.
  const auto strew = [&](const Meshes &m, uint32_t s, uint32_t material, const std::vector<GroundCell> &cells, double size, int32_t opacityFirst, uint64_t seed) {
    const Buffer vertices = upload(m.vertices.data(), m.vertices.size() * sizeof(GroundVertex), kInput);
    const Buffer indices = upload(m.indices.data(), m.indices.size() * sizeof(uint32_t), kInput);
    std::vector<Source> sources;
    int32_t map = opacityFirst;
    for (const Meshes::Mesh &mesh : m.meshes) {
      sources.push_back({vertices.address + mesh.firstVertex * sizeof(GroundVertex), indices.address + mesh.firstIndex * sizeof(uint32_t),
                         mesh.vertices, mesh.triangles, map});
      map += opacityFirst >= 0 ? static_cast<int32_t>(mesh.triangles) : 0;
    }
    const std::vector<VkDeviceAddress> blas = build(sources, false, blasBytes[s]);
    const auto first = static_cast<uint32_t>(pieces.size());
    for (const Source &source : sources) {
      pieces.push_back({source.vertices, source.vertices, source.indices, material, 1});
    }
    Rng rng(seed);
    for (const GroundCell &cell : cells) {
      const auto kind = static_cast<uint32_t>(rng() * kKinds);
      const int quarter = static_cast<int>(rng() * 4.0f);
      const double mx = cell.x + 0.5 * size, mz = cell.z + 0.5 * size;
      const Vec3 up = land.normal(mx, mz, 0.5 * size);
      place(first + kind, blas[kind], mx, land.at(mx, mz, 0.25 * size), mz, up, quarter);
      triangleTotals[s] += sources[kind].triangles;
    }
  };

  if (speedTest) {
  // The clumps' opacity maps come first: their structures are built with them.
  std::vector<uint8_t> opacity;
  const Meshes clumps = makeClumps(0.5, 6, 0.25f, 100, opacity);
  const auto farMaps = static_cast<int32_t>(opacity.size() / ((1u << (2 * kOpacityLevel)) / 8));
  const Meshes farClumps = makeClumps(1.0, 3, 0.5f, 200, opacity);
  {
    const uint32_t mapBytes = (1u << (2 * kOpacityLevel)) / 8;
    std::vector<VkMicromapTriangleEXT> triangles;
    for (uint32_t offset = 0; offset < opacity.size(); offset += mapBytes) {
      triangles.push_back({offset, kOpacityLevel, VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT});
    }
    constexpr VkBufferUsageFlags kMapInput = VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    const Buffer data = upload(opacity.data(), opacity.size(), kMapInput, 256);
    const Buffer list = upload(triangles.data(), triangles.size() * sizeof(triangles[0]), kMapInput, 256);
    usage = {static_cast<uint32_t>(triangles.size()), kOpacityLevel, VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT};
    VkMicromapBuildInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT;
    info.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
    info.flags = VK_BUILD_MICROMAP_PREFER_FAST_TRACE_BIT_EXT;
    info.mode = VK_BUILD_MICROMAP_MODE_BUILD_EXT;
    info.usageCountsCount = 1;
    info.pUsageCounts = &usage;
    info.data.deviceAddress = data.address;
    info.triangleArray.deviceAddress = list.address;
    info.triangleArrayStride = sizeof(VkMicromapTriangleEXT);
    VkMicromapBuildSizesInfoEXT sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT;
    dispatch.getMicromapBuildSizesEXT(VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &sizes);
    const Buffer storage = keep(createBuffer(sizes.micromapSize, VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0));
    VkMicromapCreateInfoEXT create{};
    create.sType = VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT;
    create.buffer = storage.buffer;
    create.size = sizes.micromapSize;
    create.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
    check(dispatch.createMicromapEXT(&create, nullptr, &g.opacity), "vkCreateMicromapEXT");
    Buffer scratch = createBuffer(std::max<VkDeviceSize>(sizes.buildScratchSize, 256), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, scratchAlignment);
    info.dstMicromap = g.opacity;
    info.scratchData.deviceAddress = scratch.address;
    submitNow([&](VkCommandBuffer cmd) {
      dispatch.cmdBuildMicromapsEXT(cmd, 1, &info);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT,
                    VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_MICROMAP_READ_BIT_EXT);
    });
    destroyBuffer(scratch);
  }

  using G = GroundTest;
  section(G::Coarse, [&] { stand(makeRings(land, cx, cz, 256, radius), G::Coarse, 0, 0, true, false); });
  section(G::Fine, [&] { stand(makeRings(land, cx, cz, 512, radius), G::Fine, 0, 0, true, false); });
  section(G::Pieces, [&] {
    const std::vector<GroundCell> near = cellsBetween(cx, cz, 1.0, 0.0, kNearPieces);
    stand(gather(near.size(), [&](size_t k, Meshes &out) {
      Rng rng(k + 3000);
      const double y = land.at(near[k].x + 0.5, near[k].z + 0.5, 0.02);
      for (int i = 0; i < 128; ++i) {
        const float x = rng(), z = rng();
        addPiece(out, rng, x, static_cast<float>(land.at(near[k].x + x, near[k].z + z, 0.01) - y), z, 8, 3);
      }
      out.meshes.push_back({0, static_cast<uint32_t>(out.vertices.size()), 0, static_cast<uint32_t>(out.indices.size() / 3), near[k].x, y, near[k].z});
    }), G::Pieces, 1, materials3()[1], false, false);
    strew(gather(kKinds, [&](size_t k, Meshes &out) {
      Rng rng(k + 5000);
      for (int i = 0; i < 32; ++i) {
        const float x = rng.in(-0.5f, 0.5f), z = rng.in(-0.5f, 0.5f);
        addPiece(out, rng, x, 0.0f, z, 6, 2);
      }
      out.meshes.push_back({0, static_cast<uint32_t>(out.vertices.size()), 0, static_cast<uint32_t>(out.indices.size() / 3), 0, 0, 0});
    }), G::Pieces, materials3()[1], cellsBetween(cx, cz, 1.0, kNearPieces, kPieces), 1.0, -1, 42);
  });
  // The clumps' own zero is their square's corner; strew() puts its middle there.
  const auto centred = [](Meshes m, float half) {
    for (GroundVertex &v : m.vertices) {
      v.x -= half;
      v.z -= half;
    }
    return m;
  };
  section(G::Clumps, [&] {
    strew(centred(clumps, 0.25f), G::Clumps, materials3()[0], cellsBetween(cx, cz, 0.5, kBlades, kClumps), 0.5, 0, 43);
    strew(centred(farClumps, 0.5f), G::Clumps, materials3()[0], cellsBetween(cx, cz, 1.0, kClumps, kFarClumps), 1.0, farMaps, 44);
  });
  const Meshes blades = makeBlades(land, cx, cz);
  section(G::Still, [&] { stand(blades, G::Still, 1, materials3()[0], false, false); });
  section(G::Moving, [&] { g.rest = stand(blades, G::Moving, 1, materials3()[0], false, true); });
  g.blades = upload(blades.blades.data(), blades.blades.size() * sizeof(uint32_t), kInput);
  g.movingVertices = static_cast<uint32_t>(blades.vertices.size());
  for (Buffer &pose : g.poses) {
    pose = keep(createBuffer(VkDeviceSize{g.movingVertices} * sizeof(GroundVertex), kInput, 0));
  }
  g.updateScratch = keep(createBuffer(std::max<VkDeviceSize>(g.updateScratchBytes, 256), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, scratchAlignment));
  }
  // Sources laid together wear the same scan on their sides.
  const auto lay = [&](std::span<const TileSource *const> laid, GroundTest::Section part) {
        const RockTiles tiles = makeRockTiles(laid, camera, kFinestRock, g.rockAngle);
        if (tiles.tiles.empty()) {
          return;
        }
        constexpr VkBufferUsageFlags kRead = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        const Buffer vertices = upload(tiles.vertices.data(), tiles.vertices.size() * sizeof(tiles.vertices[0]), kInput);
        const Buffer indices = upload(tiles.indices.data(), tiles.indices.size() * sizeof(uint32_t), kInput);
        const Buffer texels = upload(tiles.texels.data(), tiles.texels.size() * sizeof(RockTexel), kRead);
        const SurfaceLevels &sides = laid.front()->sides();
        const std::vector<RockTexel> wearTexels = surfaceTexels(sides);
        const Buffer wear = upload(wearTexels.data(), wearTexels.size() * sizeof(RockTexel), kRead);
        std::vector<Source> sources;
        std::vector<GpuRockTile> gpuTiles;
        for (const RockTiles::Tile &tile : tiles.tiles) {
          const TileSource &from = *laid[tile.source];
          sources.push_back({vertices.address + tile.firstVertex * sizeof(tiles.vertices[0]), indices.address + tile.firstIndex * sizeof(uint32_t), tile.vertices, tile.indices / 3, -1});
          triangleTotals[part] += tile.indices / 3;
          constexpr size_t kTexelBytes = sizeof(RockTexel) * kRockTileTexels * kRockTileTexels;
          gpuTiles.push_back({{tile.corner[0], tile.corner[1], tile.corner[2]}, tile.cell / kRockTexelsPerCell, {from.floor ? 2.0f : from.along.x, from.floor ? 0.0f : from.along.z}, sides.metres(), sides.size(),
                              texels.address + gpuTiles.size() * kTexelBytes, wear.address});
        }
        const Buffer table = upload(gpuTiles.data(), gpuTiles.size() * sizeof(GpuRockTile), kRead);
        const std::vector<VkDeviceAddress> blas = build(sources, false, blasBytes[part]);
        for (size_t t = 0; t < tiles.tiles.size(); ++t) {
          pieces.push_back({sources[t].vertices, table.address + t * sizeof(GpuRockTile), sources[t].indices, g.materials[2], 2});
          const auto &[x, y, z] = tiles.tiles[t].place;
          place(static_cast<uint32_t>(pieces.size() - 1), blas[t], x, y, z, kUp, 0);
        }
  };
  if (rock || ground) {
    prepareGround();
  }
  if (rock) {
    section(GroundTest::Rock, [&] { lay(wallsAround(camera), GroundTest::Rock); });
  }
  if (ground) {
    section(GroundTest::Land, [&] { lay(std::array<const TileSource *, 1>{groundSource.get()}, GroundTest::Land); });
  }
  if (records.size() > kMaxGroundRecords) {
    throw std::runtime_error("ground test: more records than the TLAS has room for");
  }
  g.records = upload(records.data(), records.size() * sizeof(records[0]), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
  g.pieces = upload(pieces.data(), pieces.size() * sizeof(pieces[0]), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
  if (speedTest) {
  g.movingPieces.assign(pieces.begin() + g.firstMovingPiece, pieces.begin() + g.firstMovingPiece + static_cast<ptrdiff_t>(g.moving.size()));

  const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GroundWindConstants)};
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &range;
  check(vkCreatePipelineLayout(device.device, &layoutInfo, nullptr, &g.layout), "vkCreatePipelineLayout");
  g.pipeline = createComputePipeline(device.device, "ground_wind.comp", g.layout);
  }

  constexpr const char *kNames[] = {"coarse rings", "fine rings", "stones and twigs", "clumps", "still blades", "moving blades", "rock", "ground"};
  for (uint32_t s = 0; s < GroundTest::kSections; ++s) {
    if (g.sections[s].count == 0) {
      continue;
    }
    std::printf("Ground test: %s: %.2f M triangles seen, %u records, structures %.0f MiB\n", kNames[s],
                static_cast<double>(triangleTotals[s]) * 1e-6, g.sections[s].count, static_cast<double>(blasBytes[s]) / (1 << 20));
  }
  VkDeviceSize all = 0;
  for (const Buffer &buffer : g.buffers) {
    VmaAllocationInfo info;
    vmaGetAllocationInfo(allocator, buffer.allocation, &info);
    all += info.size;
  }
  std::printf("Ground test: %.0f MiB in all, made in %.0f ms around %.0f %.0f\n", static_cast<double>(all) / (1 << 20),
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), cx, cz);
}

// The walls near enough to have relief; new ones are read off the land side by side.
std::vector<const TileSource *> Renderer::Impl::wallsAround(Vec3 camera) {
  const std::vector<RockWall> walls = cover->wallsAround(camera.x, camera.z, kRockRange);
  std::vector<RockWall> missing;
  for (const RockWall &wall : walls) {
    if (!rockWalls.contains(wall)) {
      missing.push_back(wall);
    }
  }
  std::vector<std::unique_ptr<TileSource>> made(missing.size());
  inParallel(missing.size(), [&](size_t i) {
    made[i] = std::make_unique<RockSource>(cover->rock(), heightfield, missing[i], cover->rockSteepness());
    made[i]->range = kRockRange;
  });
  for (size_t i = 0; i < missing.size(); ++i) {
    rockWalls[missing[i]] = std::move(made[i]);
  }
  std::vector<const TileSource *> out;
  for (const RockWall &wall : walls) {
    out.push_back(rockWalls[wall].get());
  }
  return out;
}

// Works out what lies where, and hands the GPU how it looks from afar.
void Renderer::Impl::prepareGround() {
  if (groundSource) {
    return;
  }
  const auto start = std::chrono::steady_clock::now();
  const std::shared_ptr<const RockFace> rock = landRock(heightfield, groundCover.parent_path() / loadGroundRecipe(groundCover).rock);
  cover = std::make_unique<GroundCover>(heightfield, groundCover, rock);
  groundSource = std::make_unique<GroundSource>(*cover, heightfield, kGroundRange);

  GpuLandLook look;
  look.width = cover->farWidth();
  look.height = cover->farHeight();
  look.spacing = cover->farSpacing();
  look.bandBottom = rock->bottom();
  look.bandCount = std::bit_ceil(static_cast<uint32_t>((rock->top() - rock->bottom()) / look.bandStep) + 1);
  look.dip[0] = rock->dip()[0];
  look.dip[1] = rock->dip()[1];
  std::vector<std::array<float, 4>> bands;
  const Vec3 mean = rock->meanColour();
  for (uint32_t count = look.bandCount; count > 0; count /= 2) {
    const float step = look.bandStep * static_cast<float>(look.bandCount / count);
    for (uint32_t i = 0; i < count; ++i) {
      const RockFace::Band band = rock->band(look.bandBottom + (static_cast<float>(i) + 0.5f) * step, 0.5f * step);
      bands.push_back({mean.x * band.tint.x, mean.y * band.tint.y, mean.z * band.tint.z, band.back});
    }
  }
  const std::vector<uint32_t> colours = cover->farColours();
  destroyLand();
  const auto give = [&](const void *data, VkDeviceSize bytes) {
    Buffer staging = createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    std::memcpy(staging.mapped, data, bytes);
    check(vmaFlushAllocation(allocator, staging.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
    Buffer buffer = createBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
    submitNow([&](VkCommandBuffer cmd) {
      const VkBufferCopy copy{0, 0, bytes};
      vkCmdCopyBuffer(cmd, staging.buffer, buffer.buffer, 1, &copy);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    });
    destroyBuffer(staging);
    return buffer;
  };
  landColours = give(colours.data(), colours.size() * sizeof(uint32_t));
  landBands = give(bands.data(), bands.size() * sizeof(bands[0]));
  look.colours = landColours.address;
  look.bands = landBands.address;
  landLook = give(&look, sizeof(look));
  std::printf("Ground: what lies where, worked out in %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
}

// Whether the camera has come to rest where the rock's tiles are too coarse for it, or far too fine.
bool Renderer::Impl::rockWantsRemaking(Vec3 camera, double seconds) {
  if (length(camera - restedAt) > 1e-3f) {
    restedAt = camera;
    restedFor = 0.0;
    return false;
  }
  restedFor += seconds;
  if (restedFor < 0.3 || (groundTest.parts & (GroundTest::kRock | GroundTest::kLand)) == 0) {
    return false;
  }
  float nearest = 1e9f;
  if (groundTest.shows(GroundTest::Rock)) {
    for (const auto &[wall, source] : rockWalls) {
      if (length(camera - source->middle) < 2.0f * RockWall::kSize) {
        nearest = std::min(nearest, distanceTo(*source, camera));
      }
    }
  }
  if (groundTest.shows(GroundTest::Land) && groundSource) {
    nearest = std::min(nearest, distanceTo(*groundSource, camera));
  }
  return length(camera - groundTest.middle) > 0.2f * std::max(nearest, 1.0f);
}

std::array<uint32_t, 3> Renderer::Impl::materials3() const { return groundTest.materials; }

// Bends the blades in the wind and brings their structures up to date.
void Renderer::Impl::recordGroundWind(VkCommandBuffer cmd, double seconds) {
  GroundTest &g = groundTest;
  if (!g.shows(GroundTest::Moving)) {
    return;
  }
  const uint32_t now = g.pose ^= 1u;
  memoryBarrier(cmd,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
  GroundWindConstants push;
  push.rest = g.rest.address;
  push.blades = g.blades.address;
  push.pose = g.poses[now].address;
  push.count = g.movingVertices;
  push.seconds = static_cast<float>(std::fmod(seconds, 3600.0));
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.pipeline);
  vkCmdPushConstants(cmd, g.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  vkCmdDispatch(cmd, (g.movingVertices + 63) / 64 / 256 + 1, 256, 1);

  std::vector<VkAccelerationStructureGeometryKHR> geometries(g.moving.size());
  std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(g.moving.size());
  std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(g.moving.size());
  std::vector<const VkAccelerationStructureBuildRangeInfoKHR *> rangePointers(g.moving.size());
  for (size_t i = 0; i < g.moving.size(); ++i) {
    const GroundTest::MovingMesh &mesh = g.moving[i];
    const VkDeviceSize offset = mesh.vertices - g.rest.address;
    g.movingPieces[i].vertices = g.poses[now].address + offset;
    g.movingPieces[i].before = (g.posed ? g.poses[now ^ 1u] : g.poses[now]).address + offset;
    geometries[i] = {};
    geometries[i].sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometries[i].geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geometries[i].flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto &triangles = geometries[i].geometry.triangles;
    triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    triangles.vertexData.deviceAddress = g.poses[now].address + offset;
    triangles.vertexStride = sizeof(GroundVertex);
    triangles.maxVertex = mesh.vertexCount - 1;
    triangles.indexType = VK_INDEX_TYPE_UINT32;
    triangles.indexData.deviceAddress = mesh.indices;
    infos[i] = {};
    infos[i].sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    infos[i].type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    infos[i].flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    infos[i].mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
    infos[i].srcAccelerationStructure = mesh.blas;
    infos[i].dstAccelerationStructure = mesh.blas;
    infos[i].geometryCount = 1;
    infos[i].pGeometries = &geometries[i];
    infos[i].scratchData.deviceAddress = g.updateScratch.address + g.updateScratchOffsets[i];
    ranges[i] = {mesh.triangles, 0, 0, 0};
    rangePointers[i] = &ranges[i];
  }
  g.posed = true;
  vkCmdUpdateBuffer(cmd, g.pieces.buffer, g.firstMovingPiece * sizeof(GpuGroundPiece), g.movingPieces.size() * sizeof(GpuGroundPiece), g.movingPieces.data());
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  {
    DriverLeakScope driverLeak;
    dispatch.cmdBuildAccelerationStructuresKHR(cmd, static_cast<uint32_t>(infos.size()), infos.data(), rangePointers.data());
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
}

void Renderer::Impl::recordGroundRemake(VkCommandBuffer cmd) {
  GroundTest &g = groundTest;
  if (!g.on || (g.parts & GroundTest::kRemake) == 0 || g.remade.empty()) {
    return;
  }
  std::vector<VkAccelerationStructureGeometryKHR> geometries(g.remade.size());
  std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(g.remade.size());
  std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(g.remade.size());
  std::vector<const VkAccelerationStructureBuildRangeInfoKHR *> rangePointers(g.remade.size());
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  for (size_t i = 0; i < g.remade.size(); ++i) {
    const GroundTest::MovingMesh &mesh = g.remade[i];
    geometries[i] = groundGeometry(mesh.vertices, mesh.vertexCount, mesh.indices);
    infos[i] = {};
    infos[i].sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    infos[i].type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    infos[i].flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    infos[i].mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    infos[i].dstAccelerationStructure = mesh.blas;
    infos[i].geometryCount = 1;
    infos[i].pGeometries = &geometries[i];
    infos[i].scratchData.deviceAddress = g.remadeScratch.address + g.remadeOffsets[i];
    ranges[i] = {mesh.triangles, 0, 0, 0};
    rangePointers[i] = &ranges[i];
  }
  {
    [[maybe_unused]] DriverLeakScope driverLeak;
    dispatch.cmdBuildAccelerationStructuresKHR(cmd, static_cast<uint32_t>(infos.size()), infos.data(), rangePointers.data());
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
}

// Copies the records of what is shown behind the TLAS's others; how many.
uint32_t Renderer::Impl::copyGroundRecords(VkCommandBuffer cmd, uint32_t behind) {
  const GroundTest &g = groundTest;
  if (!g.built || !g.on) {
    return 0;
  }
  constexpr VkDeviceSize kRecord = sizeof(VkAccelerationStructureInstanceKHR);
  uint32_t count = 0;
  std::vector<VkBufferCopy> copies;
  for (uint32_t s = 0; s < GroundTest::kSections; ++s) {
    if (g.shows(static_cast<GroundTest::Section>(s)) && g.sections[s].count > 0) {
      copies.push_back({g.sections[s].first * kRecord, (VkDeviceSize{behind} + count) * kRecord, g.sections[s].count * kRecord});
      count += g.sections[s].count;
    }
  }
  if (!copies.empty()) {
    vkCmdCopyBuffer(cmd, g.records.buffer, tlasRecords.buffer, static_cast<uint32_t>(copies.size()), copies.data());
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT);
  }
  return count;
}

} // namespace meridian
