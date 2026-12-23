#pragma once

#include <meridian/terrain/terrain.h>

#include <filesystem>

namespace meridian::cook {

// A height map knows the land down to some metres. This carves what lies between that and the
// rock's own detail: water and slides run chutes into steep slopes and lay fans below them, and
// the beds of the rock (a recipe, rock.h) stand out as walls where they are massive and step back
// as ledges where they are thin. `runs`: how often the water runs; `ledges`: how strong, 1 as usual.
Heightfield carveLand(const Heightfield &land, const std::filesystem::path &rock, int runs, float ledges);

} // namespace meridian::cook
