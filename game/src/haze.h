#pragma once

#include <meridian/renderer/renderer.h>
#include <meridian/terrain/terrain.h>

// The air over the Napf (--haze; docs/history/decisions.md "Summer haze").
enum class Haze { Clean, Summer, SummerHazy, Clear, Fair };

meridian::Atmosphere atmosphereFor(Haze haze, float valleyFloorKm);
// The 5th percentile of the terrain heights, km above sea level.
float valleyFloorKm(const meridian::Heightfield &terrain);
