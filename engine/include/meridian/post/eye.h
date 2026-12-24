#pragma once

// What somebody standing in the scene would see, and how that is brought to a screen
// (docs/designs/eye.md). Neither has a look or knows a place: a look is the game's (Grade).

#include <meridian/math/vec3.h>

namespace meridian {

// Its state is worked out on the GPU from the light on the things near the camera, whatever
// their own colour (histogram.comp, exposure.comp).
struct Eye {
  bool on = true; // off: a camera that meters the picture (Exposure)

  // Brightness. White in the light near by comes out so many stops over the screen's white:
  // eyes take the brightest wide things for white, and those are rarely white cards.
  float lighter = 0.5f;
  float open = 0.2f;       // the share that the light in the open has: shade stays shade
  float highlights = 1.6f; // times white, what the brightest twentieth stays under
  // Eyes get used to each part of what they see (a sky from the shade stays blue), while by day a
  // screen needs the scene's own contrast. So only what doesn't fit on it gives way: regions more
  // than `brightFrom` stops over grey keep the share `brightKept` of what is over; white is 2.5.
  // Dark ones keep `darkKept`, from Exposure::localFrom on.
  float brightFrom = 2.6f;
  float brightKept = 0.2f;
  float darkKept = 0.8f;

  // Colours look the stronger the more light there is (Hunt): how much of that is given back
  // on a screen that has less, 0 to 1.
  float colour = 1.0f;

  // How far white is followed where the light is bluer than day's, as in shade, and where it is
  // warmer, as under a low sun; the share the open has in it; and how fast (1/s).
  float whiteCool = 0.5f;
  float whiteWarm = 0.2f;
  float whiteOpen = 0.25f;
  float whitePace = 0.2f;

  bool operator==(const Eye &) const = default;
};

struct Screen {
  float white = 200.0f; // cd/m^2 that white has on it

  bool operator==(const Screen &) const = default;
};

// Times as colourful as on a screen with `screenWhite` things look where a white card has
// `card` cd/m^2: CAM16's luminance factor, with a fifth of white as what eyes are used to.
float hunt(float card, float screenWhite);

// Brings linear Rec.2020 light, 1 being white, to a screen that goes up to `peak` times its
// white: straight in the middle, rolling off at the top, hue mostly kept. Linear Rec.2020.
Vec3 toScreen(Vec3 rec2020, float peak = 1.0f);

} // namespace meridian
