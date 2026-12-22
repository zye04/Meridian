#pragma once

#include <meridian/math/vec3.h>

#include <array>
#include <cmath>

namespace meridian {

// The atmosphere scatters and absorbs at four wavelengths instead of at red,
// green and blue: three miss ozone's absorption peak near 600 nm, which turns
// the blue of dusk magenta. kSpectrumToRgb (atmosphere.glsl) turns the result
// into linear Rec.709, relative to the sun above the air. Wavelengths and
// matrix fitted to 48 wavelengths (360-830 nm) over sky and sunlight, sun
// from 90 to -8 degrees: 0.6 % rms of the luminance
// (docs/history/designs/2026-12-22-sky-from-physics.md).
constexpr std::array<float, 4> kSpectrumWavelengths = {440.0f, 510.0f, 570.0f, 630.0f}; // nm
// The wavelengths an Atmosphere's red, green and blue coefficients stand for.
constexpr Vec3 kRgbWavelengths = {680.0f, 550.0f, 440.0f};
// Earth's ozone at its densest (1/km; 300 Dobson units, Bruneton 2017's cross
// sections) at kSpectrumWavelengths, and what Atmosphere::ozoneAbsorption
// holds for the same air in green.
constexpr std::array<float, 4> kOzoneSpectrum = {0.000085f, 0.000861f, 0.002511f, 0.001728f};
constexpr float kOzoneGreen = 0.001881f;

// Coefficients given at kRgbWavelengths, at kSpectrumWavelengths: a power law
// of the wavelength between neighbours, as air and haze follow.
inline std::array<float, 4> toSpectrum(Vec3 rgb) {
  std::array<float, 4> result{};
  for (size_t i = 0; i < result.size(); ++i) {
    const float nm = kSpectrumWavelengths[i];
    const bool blue = nm < kRgbWavelengths.y;
    const float a = blue ? rgb.z : rgb.y, b = blue ? rgb.y : rgb.x;
    const float from = blue ? kRgbWavelengths.z : kRgbWavelengths.y;
    const float to = blue ? kRgbWavelengths.y : kRgbWavelengths.x;
    const float t = std::log(nm / from) / std::log(to / from);
    result[i] = a > 0.0f && b > 0.0f ? a * std::pow(b / a, t) : a + (b - a) * t;
  }
  return result;
}

} // namespace meridian
