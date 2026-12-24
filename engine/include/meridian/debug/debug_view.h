#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace meridian {

// What the screen shows instead of the tonemapped frame (Renderer::setDebugView).
// The views read the render-sized scene attachments directly, before the
// upscaler, so ids and colours don't smear.
enum class DebugView : uint32_t {
  None,
  // The diffuse albedo the shading used (scene attachment 3).
  BaseColor,
  // The frame's luminance in EV relative to 18% grey after exposure, one
  // colour per EV (luminanceViewLegend).
  Luminance,
  // World normal the shading used, 0.5 + 0.5 n as sRGB (up is light green);
  // sky black.
  Normal,
  // Perceptual roughness: black 0 (and sky), white 1.
  Roughness,
  // Movement since the last frame, in render pixels: hue the direction,
  // brightness the length (black: still, full: 32 pixels and over).
  Motion,
  // Distance from the camera: white 0.1 m, a fifth darker per factor of 10,
  // black at 10 km, with a line at every doubling; sky blue.
  Depth,
  // The wind 2 m above the ground, gusts included: blue calm, green 5 m/s,
  // red 20 m/s and over, with arrows the way it blows; dark where it is slack
  // behind plants. Sky black.
  Wind,
  Count,
};

const char *debugViewName(DebugView view);
std::optional<DebugView> parseDebugView(std::string_view name);
// The luminance view's colours per EV, the same way.
std::string luminanceViewLegend();

// What a pixel shows. Must match the kinds in debug_id.glsl.
enum class PickKind : uint32_t { Sky, Triangles, Terrain };

const char *pickKindName(PickKind kind);

// The surface at one render pixel of the last frame (Renderer::pick).
struct PixelPick {
  uint32_t x = 0;
  uint32_t y = 0;
  PickKind kind = PickKind::Sky;
  uint32_t instance = 0; // hand-placed ones have their own, all else the same
  std::optional<uint32_t> material;
  // The glTF name (Renderer::setMaterialName), empty if unnamed.
  std::string materialName;
  // Metres from the camera (flat world); infinite on the sky.
  float distance = 0.0f;
  // Linear diffuse albedo (the BaseColor view's value).
  float baseColor[3] = {0.0f, 0.0f, 0.0f};
  // The HDR frame at the pixel: RGB in cd/m^2 (after the clouds) and its EV relative to 18% grey after exposure (the Luminance
  // view's value); the exposure it was shaded with.
  float hdr[3] = {};
  float ev = 0.0f;
  float exposure = 0.0f;
};

} // namespace meridian
