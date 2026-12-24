#include "haze.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

// Summer aerosol over the Swiss Plateau and the Napf, from the boundary
// layer's optical depth at 550 nm and its scale height in km (derivation and
// sources in docs/decisions.md, "Summer haze").
meridian::Atmosphere summerHaze(float opticalDepth, float scaleHeight) {
  meridian::Atmosphere atmosphere;
  // Extinction on the Plateau floor (0.5 km); the density reference is sea
  // level.
  const float extinction =
      opticalDepth / scaleHeight * std::exp(0.5f / scaleHeight);
  // Continental aerosol's Angstrom exponents (1.42 above 500 nm, 1.11
  // below) at the 680/550/440 nm the RGB coefficients stand for.
  atmosphere.mieExtinction = meridian::Vec3{0.740f, 1.0f, 1.281f} * extinction;
  atmosphere.mieScattering = atmosphere.mieExtinction * 0.925f;
  atmosphere.mieScaleHeight = scaleHeight;
  atmosphere.miePhaseG = 0.7f;
  return atmosphere;
}

// Summer haze as a boundary layer over the valley floor: near well mixed
// below a sharp-ish top, plus a thin free-troposphere background above it,
// so views from above the layer look through little haze while long paths
// in the valleys stay hazy. layerAod: AOD(550) from the floor to the top.
meridian::Atmosphere summerLayerHaze(float floorKm, float layerAod) {
  constexpr float kLayerDepthKm = 1.2f;      // top above the valley floor
  constexpr float kLayerFadeKm = 0.25f;      // smoothstep width around the top
  constexpr float kScaleHeightKm = 2.0f;     // inside the layer
  constexpr float kBackgroundAod = 0.01f;    // AOD(550) above the top
  constexpr float kBackgroundHeightKm = 2.0f;
  const float top = floorKm + kLayerDepthKm;
  // Sea-level extinction from the layer's optical depth, integrated
  // numerically (midpoint) over the profile from the floor to its fade end.
  const float end = top + 0.5f * kLayerFadeKm;
  constexpr int kSteps = 2000;
  const float dh = (end - floorKm) / kSteps;
  float shape = 0.0f;
  for (int i = 0; i < kSteps; ++i) {
    const float h = floorKm + (i + 0.5f) * dh;
    const float t = std::clamp((h - (top - 0.5f * kLayerFadeKm)) / kLayerFadeKm, 0.0f, 1.0f);
    shape += std::exp(-h / kScaleHeightKm) * (1.0f - t * t * (3.0f - 2.0f * t)) * dh;
  }
  const float extinction = layerAod / shape;
  meridian::Atmosphere atmosphere = summerHaze(layerAod, kScaleHeightKm);
  atmosphere.mieExtinction = meridian::Vec3{0.740f, 1.0f, 1.281f} * extinction;
  atmosphere.mieScattering = atmosphere.mieExtinction * 0.925f;
  atmosphere.mieLayerTop = top;
  atmosphere.mieLayerFade = kLayerFadeKm;
  atmosphere.mieBackgroundScaleHeight = kBackgroundHeightKm;
  atmosphere.mieBackground = kBackgroundAod / (extinction * kBackgroundHeightKm *
                                               std::exp(-top / kBackgroundHeightKm));
  std::printf("Haze layer: floor %.2f km, top %.2f km, sea-level extinction %.3f/km (550 nm), "
              "AOD %.2f + %.2f above, background %.3f of the layer\n",
              floorKm, top, extinction, layerAod, kBackgroundAod, atmosphere.mieBackground);
  return atmosphere;
}

// Layer AODs: summer = a clean summer day after a front, the low end of
// Ingold 2001's Swiss range; clear (the default) = a third of it, the clear
// air of the reference aerials (decisions.md "Haze profile against the
// aerial reference").
constexpr float kSummerLayerAod = 0.03f;
constexpr float kClearLayerAod = 0.01f;

} // namespace

// The presets are Earth's air by its height above the sea.
static meridian::Atmosphere fromTheSea(Haze haze, float valleyFloorKm) {
  switch (haze) {
  case Haze::Summer:
    return summerLayerHaze(valleyFloorKm, kSummerLayerAod);
  case Haze::Clear:
    return summerLayerHaze(valleyFloorKm, kClearLayerAod);
  case Haze::SummerHazy:
    return summerHaze(0.2f, 1.5f);
  case Haze::Fair: // a clear day: Europe's means over the years are 0.06 to 0.16
    return summerHaze(0.06f, 1.5f);
  case Haze::Clean:
    break;
  }
  return {};
}

meridian::Atmosphere atmosphereFor(Haze haze, float valleyFloorKm, float aboveSeaKm) {
  return fromTheSea(haze, valleyFloorKm + aboveSeaKm).raised(aboveSeaKm);
}

float valleyFloorKm(const meridian::Heightfield &terrain) {
  std::vector<uint64_t> histogram(65536, 0);
  for (const uint16_t v : terrain.samples) {
    ++histogram[v];
  }
  const uint64_t target = terrain.samples.size() / 20;
  uint64_t seen = 0;
  size_t bin = 0;
  for (; bin < histogram.size() && seen + histogram[bin] <= target; ++bin) {
    seen += histogram[bin];
  }
  return (terrain.minHeight + terrain.heightScale * static_cast<float>(bin)) * 0.001f;
}
