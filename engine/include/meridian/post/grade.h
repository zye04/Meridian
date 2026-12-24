#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "meridian/math/vec3.h"

namespace meridian {

// Scene-referred colour grade, applied in linear Rec.2020 before AgX. The
// default is identity. This is the CPU reference of the GPU LUT bake.

// Band centres and half-width in OKLCh hue degrees (raised-cosine windows).
constexpr float kGreensHue = 140.0f, kBluesHue = 250.0f, kBrownsHue = 60.0f;
constexpr float kHueBandHalfWidth = 45.0f;

// OKLCh hue band: rotation (positive = increasing hue) and chroma scale.
struct HueBand {
  float hueShiftDegrees = 0.0f;
  float saturation = 1.0f;
};

struct Grade {
  // Source white: CIE daylight locus at kelvin (Planckian below 4000 K,
  // blended over 4000..5000 K), moved by tint (Duv, positive = greener
  // source, so the image turns magenta) along the Planckian isotherm.
  float temperatureKelvin = 6504.0f;
  float tint = 0.0f;
  float exposureEv = 0.0f;
  Vec3 slope{1, 1, 1}, offset{0, 0, 0}, power{1, 1, 1};
  float contrast = 1.0f;
  // How much faster the picture falls off below its middle, in stops a stop: the
  // contrast a camera adds. Bright things stay where they are (clouds keep their
  // shading), the last darks aren't crushed, and it goes by brightness, so no
  // colour grows stronger.
  float depth = 0.0f;
  float saturation = 1.0f;
  HueBand greens{}, blues{}, browns{};
  // Display chroma brought back toward the graded colour's own saturation
  // (OKLab C / L) where AgX's shoulder takes it, weighted by display
  // lightness (none below kHighlightChromaLightness.x, all from .y), hue
  // kept: 0 = AgX as is, 1 = the full saturation back.
  float highlightChroma = 0.0f;
  // The display curve. 0: AgX, soft over a wide range. Above 0: a camera's,
  // straight up to this share of white, then rolling off to it. AgX brings
  // everything over half of white close together, which flattens what is mostly
  // that bright: clouds, snow.
  float straight = 0.0f;
  // How much of a color's hue that curve keeps as it rolls off. 0: each channel
  // on its own, which turns a bright orange (a sunset) yellow; 1: all of it.
  // Light far over white still bleaches.
  float hueHold = 0.0f;
  // Over 0: brought to a screen that goes up to so many times its white (toScreen(), eye.h);
  // the curves above and highlightChroma then count for nothing. SDR: 1.
  float peak = 0.0f;
};

// Where Grade::depth begins (stops over grey, easing in downwards) and where it
// lets go of the darks.
constexpr float kDepthTop[2] = {0.2f, 2.0f};
constexpr float kDepthLow[2] = {-5.5f, -2.5f};

// Display OKLab lightness and chroma over which highlightChroma fades in
// (below that chroma a near-white's hue is mostly AgX's rounding), and the
// most it multiplies a display colour's chroma (the sky needs ~3x).
constexpr float kHighlightChromaLightness[2] = {0.55f, 0.85f};
constexpr float kHighlightChromaMinChroma[2] = {0.004f, 0.008f};
constexpr float kHighlightChromaMaxScale = 4.0f;
// Times over white by which Grade::hueHold has faded to 1 / e.
constexpr float kHueHoldBleach = 8.0f;
// Of the light over white, what a camera's channels take of each other's: a glare
// goes to white, not to pure yellow.
constexpr float kCameraLeak = 0.06f;

// OKLab of a linear Rec.709 colour, as the grade computes it (through
// Rec.2020); for checks of the LUT.
Vec3 rec709ToOklab(Vec3 rec709);

// Row-major Rec.2020 -> Rec.2020 CAT02 adaptation from the (kelvin, tint)
// white to D65 (the daylight locus at 6504 K, so 6504/0 is exactly identity).
std::array<float, 9> whiteBalanceMatrix(float kelvin, float tint);

Vec3 gradeColor(const Grade &grade, Vec3 rec2020);

// Stops Grade::depth 1 takes from a brightness `stops` over grey (0.18).
float depthStops(float stops);

// grade_lut.comp's agxDisplay(): scene-linear Rec.709 in, display-linear
// Rec.709 out (not clamped).
Vec3 agxDisplay(Vec3 rec709);

// The same with a camera's curve (Grade::straight, over 0).
Vec3 cameraDisplay(Vec3 rec709, float straight, float hueHold = 0.0f);

// The whole display transform the LUT bakes: grade, curve, highlight chroma.
Vec3 gradeDisplay(const Grade &grade, Vec3 rec709);

// The LUT's log2 shaper, over a range past AgX's +4.03 EV clamp so a
// negative grade exposure can bring highlights back.
constexpr float kLutMinEv = -12.47393f, kLutMaxEv = 8.0f;
float shaperEncode(float x);
float shaperDecode(float t);

// Texel (i, j, k) at index i + N * (j + N * k) holds the graded AgX output
// for shaper coordinates (i, j, k) / (N - 1) of the AgX-inset colour.
constexpr uint32_t kGradeLutSize = 129;
std::vector<std::array<float, 4>> bakeGradeLut(const Grade &grade);

// The tonemap's lookup: inset, shaper, trilinear.
Vec3 sampleGradeLut(std::span<const std::array<float, 4>> lut, Vec3 rec709);

// The grade file: a flat, human-readable JSON object, one key per line, the
// C++ field names (vectors as [r, g, b], bands as nested objects). Missing
// or malformed keys keep the base's value, so a partial file is valid; other keys
// (the game's sun and haze) are ignored here and read with the helpers below,
// which look a top-level key up in a JSON object text.
std::string gradeToJson(const Grade &grade);
// Keys missing from `json` keep `base`'s values.
Grade gradeFromJson(std::string_view json, const Grade &base = Grade{});
std::optional<float> jsonNumber(std::string_view json, std::string_view key);
std::optional<std::string> jsonString(std::string_view json, std::string_view key);

} // namespace meridian
