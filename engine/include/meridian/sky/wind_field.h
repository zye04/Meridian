#pragma once

#include <meridian/math/vec3.h>
#include <meridian/sky/weather.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace meridian {

struct Heightfield;

// What the land does to the wind, for every wind at once. Air pressed over a
// hill speeds up at its crest and slows at its foot and in valleys; in the
// linear theory of flow over hills (Jackson and Hunt 1975, here its inviscid
// outer flow) the change is a matrix times the wind, so one bake serves every
// direction and speed. What that theory leaves out, the slack air behind
// steep ground, is baked for eight directions (Winstral et al. 2002).
//
// Maps are square, `size` texels over `period` meters, and repeat like the
// mirrored terrain does; texel (i, j) is centred on ((i + 0.5) cell, (j +
// 0.5) cell). wind_field.glsl reads the same maps the same way.
struct WindLand {
  uint32_t size = 0;
  float periodX = 1.0f, periodZ = 1.0f;
  // Txx, Txz, Tzz of the change (T times the wind), and the ground's height
  // over the land within a kilometre or so (m).
  std::vector<std::array<float, 4>> flow;
  // The large slopes, dh/dx and dh/dz.
  std::vector<std::array<float, 2>> slope;
  // Per direction the wind blows toward, 45 degrees apart from +x to +z: how
  // open the ground is to it, 1 open to 0 in the lee.
  std::vector<std::array<float, 8>> open;
};

WindLand bakeWindLand(const Heightfield &field, uint32_t size = 512);

// The steady wind (m/s, xz) 10 m above the ground at world (x, z).
// `heating`: -1 (clear night, air drains downhill) .. 1 (full sun on the
// ground, it rises along the slopes).
Vec3 landWind(const WindLand &land, const WindState &wind, float x, float z, float heating);

// The heating under a sky: the sun's height and the cloud cover.
float slopeHeating(float sunElevationSine, float coverage);

// What stands on a patch of ground: the height of its plants (m, by leaf area)
// and their one-sided leaf area per area of ground.
struct Canopy {
  float height = 0.0f;
  float leafArea = 0.0f;
};

// The air over and between what stands on the ground, relative to the wind
// 10 m over open ground there. `height` is how high the plants' drag, here or
// upwind, shapes the air; the speeds are at that height and at a tenth of it.
struct CoverAir {
  float height = 2.0f;
  float top = 0.0f, low = 0.0f;
  float friction = 0.0f; // the friction velocity, which turbulence scales with
};

// How plants slow the air, per direction the wind blows toward: it adjusts
// over a distance set by their drag as it enters a forest, and recovers over
// some tree heights in a clearing or behind the edge.
struct WindCover {
  uint32_t width = 0, height = 0; // cells, x and z
  float cell = 8.0f;
  float originX = 0.0f, originZ = 0.0f; // corner of cell (0, 0)
  // [direction][z][x], packed (packCoverAir).
  std::vector<uint32_t> air;
};
WindCover bakeWindCover(std::span<const Canopy> canopy, uint32_t width, uint32_t height,
                        float cell, float originX, float originZ);
uint32_t packCoverAir(const CoverAir &air);
CoverAir unpackCoverAir(uint32_t packed);
// Speed over open ground, and with cover, at `height`, relative to 10 m open.
float openProfile(float height);
float coverProfile(const CoverAir &air, float height);

// Air anything else sets moving, added to the wind: a gust front, a fan, a
// rotor's downwash, a blast, a whirl, the wake of something passing. Strongest
// at `radius` for the last two, fading beyond.
struct WindSource {
  Vec3 position;
  float radius = 1.0f;
  Vec3 velocity;        // m/s at the centre
  float outward = 0.0f; // m/s away from the centre
  float swirl = 0.0f;   // m/s around the vertical through it
};
constexpr uint32_t kMaxWindSources = 16;
// "X,Y,Z,RADIUS,OUTWARD[,SWIRL]"; throws on anything else.
WindSource parseWindSource(const std::string &text);

// The weather's share of the wind at one moment.
struct Air {
  WindState wind;
  // How far the eddies have been carried (xz) and have aged (m of travel),
  // each modulo its period.
  float offsetX = 0.0f, offsetZ = 0.0f;
  float travel = 0.0f;
  float heating = 0.0f; // slopeHeating
};
Air airOf(const Weather &weather, float heating);

// The wind anywhere: the weather's, shaped by land and cover, with its eddies
// and every source. The one place to ask; wind.glsl is the same on the GPU.
struct WindField {
  WindLand land;   // size 0: flat
  WindCover cover; // width 0: open ground
  std::vector<WindSource> sources;

  // m/s at a world position `height` meters above the ground.
  Vec3 at(const Air &air, Vec3 position, float height) const;
};

// Wind speed inside plants of height `canopy` at `height` above the ground,
// relative to the wind at their tops (Cionco 1965): exponential, steeper the
// more leaf area (m^2 per m^2 of ground) stands there.
float canopyWind(float height, float canopy, float leafAreaIndex);

} // namespace meridian
