#pragma once

#include <meridian/renderer/renderer.h>
#include <meridian/terrain/terrain.h>

// The air over the Napf (--haze; docs/decisions.md "Summer haze").
enum class Haze { Clean, Summer, SummerHazy, Clear, Fair };

// `valleyFloorKm`: in the world's own heights. `aboveSeaKm`: how high their zero lies (Place::aboveSea).
meridian::Atmosphere atmosphereFor(Haze haze, float valleyFloorKm, float aboveSeaKm);
// The 5th percentile of the terrain heights, km above sea level.
float valleyFloorKm(const meridian::Heightfield &terrain);
