#pragma once

#include <meridian/math/vec3.h>
#include <meridian/sky/weather.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <vector>

namespace meridian {

// Skies of one height grown ahead of time (cloud_volume.h), from few clouds to
// many: each place shows the one its weather asks for. All of one block size.
struct GrownSky {
  std::filesystem::path path; // a file, or a folder of a series' moments
  float cover = 0.5f;         // the share of the ground under its clouds, 0-1
};
struct CloudFamily {
  CloudHeight height = CloudHeight::Low;
  std::vector<GrownSky> skies; // fewest clouds first
  bool everywhere = false;     // its fullest sky, whatever the weather
};
// Reads families from a JSON file: skies by height, their folders under `folder`
// (from the file's own place):
//   {"folder": "clouds", "low": [{"sky": "few", "cover": 0.2}], "high": [...]}
// The heights: low, middle, high, storm. Throws std::runtime_error naming the file.
std::vector<CloudFamily> loadCloudFamilies(const std::filesystem::path &path);

// The plane over a layer is cut into tiles that ride with the wind; around each
// corner lies one sky of the family, shifted by an amount of its own. The corners
// repeat after kCloudTilePeriod blocks, kCloudTiles of them along each side.
// Must match cloudTiles in cloud_volume.glsl.
constexpr uint32_t kCloudTilePeriod = 64;
constexpr uint32_t kCloudTiles = 71;
constexpr uint32_t kNoSky = 15; // clear, in CloudTile::skies
struct CloudTile {
  uint32_t shift = 0; // of 65536 of a block: x, z << 16
  // The sky here | the one before it << 4 | sixteenths of a tile to the nearest
  // corner with a sky << 8 | how far (of 65535) the new one has swept over the
  // tile << 16.
  uint32_t skies = 0;
};

struct CloudSpread {
  // How unevenly clouds lie over tens of kilometers: 0 the same amount all over.
  float strength = 1.0f;
  // How far (m) apart thick and clear stretches are, about.
  float size = 60000.0f;
  // Most skies of one family in memory at once.
  int kinds = 3;
  // Seconds a sky takes to sweep over a tile in another's place.
  float change = 300.0f;

  bool operator==(const CloudSpread &) const = default;
};

// Which sky of a family lies where.
class CloudCover {
public:
  // `block`: the skies' width (m); `covers`: theirs, ascending; `first`: what
  // CloudTile calls the first of them.
  CloudCover(uint32_t seed, float block, std::vector<float> covers, uint32_t first);

  // Where the tiles are: the corner (0, 0) at offset (world xz, m).
  struct Place {
    float offset[2] = {};
    Vec3 camera{};
  };
  // The cover (0-1) the weather asks for at a world position.
  using Wanted = std::function<float(Vec3)>;
  // How strongly the land there draws clouds over it (0-1), as high ground in the sun does: by
  // day the first and the most stand over the peaks, and it is never a clear stretch that lies there.
  using Drawn = std::function<float(Vec3)>;

  // Moves on to `seconds`. The first call after a restart settles everything;
  // later ones look at a part of the corners each, and only skies in `ready`
  // (bits) take a tile over.
  void update(const Place &place, const Wanted &wanted, const CloudSpread &spread, double seconds,
              uint32_t ready, const Drawn &drawn = {});

  // Lays every sky with this point of its block (0-1 along x, z) on a tile's corner,
  // give or take a little, instead of anyhow: clouds nearly as wide as a tile stay
  // whole. Once.
  void centre(float x, float z);

  void restart() { started_ = false; }
  bool started() const { return started_; }

  std::span<const CloudTile> tiles() const { return tiles_; }
  // Bits: the skies to have in memory, and those that lie anywhere.
  uint32_t kinds() const { return kinds_; }
  uint32_t shown() const;
  // The mean of `values` (one a sky; clear air: 0) over the tiles within `reach` (m).
  float mean(const Place &place, std::span<const float> values, float reach) const;
  float side() const { return side_; } // m between corners

private:
  struct Corner {
    uint8_t now = kNoSky; // counted from 0 here
    uint8_t before = kNoSky;
    float swept = 1.0f;
    float pick = 0.0f; // 0-1: the higher, the sooner it takes the fuller sky
    float uneven = 0.0f; // standard normal, alike nearby
  };
  void scatter(float size);
  float amount(const Corner &corner, float cover, float strength, float drawn) const;
  uint8_t choose(const Corner &corner, float amount, uint32_t among) const;
  void chooseKinds(int most);
  Vec3 position(const Place &place, uint32_t index) const;
  void pack(uint32_t index);
  void measureClear();

  float side_ = 0.0f;
  std::vector<float> covers_;
  uint32_t first_ = 0;
  uint32_t seed_ = 0;
  float size_ = 0.0f;
  std::vector<Corner> corners_;
  std::vector<CloudTile> tiles_;
  std::vector<float> asked_; // the amounts near the camera, this round
  std::array<uint32_t, kNoSky + 1> held_{}; // tiles each sky lies on or leaves
  uint32_t kinds_ = 0;
  uint32_t next_ = 0;
  double seconds_ = 0.0;
  bool started_ = false;
  bool moved_ = true; // a corner got a sky or lost one
};

} // namespace meridian
