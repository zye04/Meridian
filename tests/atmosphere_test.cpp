#include <meridian/renderer/renderer.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace meridian;

namespace {

// What dims green light at a height, per km, as sampleMedium() in atmosphere.glsl has it.
struct Dims {
  float air, haze;
};
Dims dims(const Atmosphere &a, float h) {
  const float edge = a.mieLayerTop > 0.0f ? std::clamp((h - (a.mieLayerTop - 0.5f * a.mieLayerFade)) / a.mieLayerFade, 0.0f, 1.0f) : 0.0f;
  const float layer = 1.0f - edge * edge * (3.0f - 2.0f * edge);
  return {a.rayleighScattering.y * std::exp(-h / a.rayleighScaleHeight),
          a.mieExtinction.y * (std::exp(-h / a.mieScaleHeight) * layer + a.mieBackground * std::exp(-h / a.mieBackgroundScaleHeight))};
}

} // namespace

TEST_CASE("atmosphere: a world that lies high has the air of that height") {
  Atmosphere layered;
  layered.mieLayerTop = 3.4f;
  layered.mieLayerFade = 0.25f;
  layered.mieBackground = 0.2f;
  layered.mieBackgroundScaleHeight = 2.5f;
  for (const Atmosphere &sea : {Atmosphere{}, layered}) {
    for (const float up : {0.0f, 0.4f, 1.95f, 3.0f}) {
      const Atmosphere high = sea.raised(up);
      CHECK(high.ozonePeak == doctest::Approx(sea.ozonePeak - up));
      for (const float h : {0.0f, 0.3f, 1.0f, 2.5f, 8.0f}) {
        CAPTURE(up);
        CAPTURE(h);
        CHECK(dims(high, h).air == doctest::Approx(dims(sea, h + up).air).epsilon(0.001));
        CHECK(dims(high, h).haze == doctest::Approx(dims(sea, h + up).haze).epsilon(0.001));
      }
    }
  }
  CHECK(Atmosphere{}.raised(0.0f) == Atmosphere{});
}

TEST_CASE("atmosphere: a world over its haze layer sees only what is above it") {
  Atmosphere layered;
  layered.mieLayerTop = 1.0f;
  layered.mieBackground = 0.1f;
  const Atmosphere high = layered.raised(2.0f);
  CHECK(high.mieLayerTop > 0.0f); // 0 would mean that the layer has no top
  CHECK(dims(high, 0.5f).haze == doctest::Approx(dims(layered, 2.5f).haze).epsilon(0.001));
}
