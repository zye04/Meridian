#include <meridian/control/renderer_settings.h>

namespace meridian::control {

namespace {


} // namespace

// Docs come from renderer.h's comments; ranges from the old flag parser
// (app/run_options.cpp) or setEffects' clamps, whichever is narrower.
void registerRendererSettings(Registry &r) {
  using S = RendererSettings;

  add(r,
      {.key = "sky.cloud-base-light",
       .doc = "Light deep inside clouds and at their bases (0 = off).",
       .range = Range{0.0f, 2.0f},
       .legacyEffect = "cloud-base-light"},
      &S::effects, &Effects::cloudBaseLight);

  add(r,
      {.key = "path-tracing.bounces",
       .doc = "Surfaces a path visits before it stops; fewer is faster and darker in deep shade.",
       .range = Range{1, 16}},
      &S::pathBounces);

  add(r,
      {.key = "path-tracing.samples",
       .doc = "Paths per render pixel and frame. The cost grows with it, the noise shrinks.",
       .range = Range{1, 8}},
      &S::pathSamples);

  add(r,
      {.key = "path-tracing.cap",
       .doc = "Most exposed luminance one path's indirect light may add (grey is 0.18): lower is "
              "calmer and loses light. 0: no cap.",
       .range = Range{0.0f, 1000.0f}},
      &S::pathCap);

  add(r,
      {.key = "path-tracing.memory",
       .doc = "Remembers the light surfaces send back, over any number of bounces, and ends paths "
              "at their second surface where it is known: faster and calmer. Off: every path "
              "follows path-tracing.bounces surfaces."},
      &S::pathMemory);

  add(r,
      {.key = "path-tracing.jitter",
       .doc = "Every frame looks through other points of its pixels. Off: to hold two frames against "
              "each other."},
      &S::jitter);
  add(r,
      {.key = "path-tracing.motion-sharpness",
       .doc = "What moves over the screen. Less than 0: softened, -1 the most, which calms what is finer "
              "than two pixels. More: sharpened, which makes it flicker; more than 1 looks harsh.",
       .range = Range{-1.0f, 1.5f}},
      &S::pathMotionSharpness);
  add(r,
      {.key = "path-tracing.sharpness",
       .doc = "The same for a picture at rest.",
       .range = Range{-1.0f, 1.5f}},
      &S::pathSharpness);

  add(r,
      {.key = "land.on",
       .doc = "Where the terrain has a .ground.json: rock and ground as real relief near the eye and in "
              "their own colours far away, while path tracing."},
      &S::land, &LandSettings::on);
  add(r,
      {.key = "land.relief",
       .doc = "Rays and light walk over the land's texels: stones, cracks and ledges finer than its "
              "triangles have depth and shadow, and no change of detail is seen. Off: some 2 ms less on an "
              "RTX 4080."},
      &S::land, &LandSettings::relief);
  add(r, {.key = "land.stands", .doc = "The stones and plants that stand on the land."}, &S::land, &LandSettings::stands);
  add(r,
      {.key = "land.leaf-pixels",
       .doc = "Blades of grass and leaves thinner than so many pixels have the light of their whole tuft and not each its own: "
              "calmer, above all in motion. 0: each its own, as in a photograph, and restless.",
       .range = Range{0.0f, 4.0f}},
      &S::land, &LandSettings::leafPixels);
  add(r,
      {.key = "land.seen",
       .doc = "How far off stones and plants are there and not painted on the land. 1: until they are "
              "five pixels large. 0.6: the same to the eye in the meadow, and 0.4 ms less on an RTX 4080.",
       .range = Range{0.02, 3}},
      &S::land, &LandSettings::standsSeen);
  add(r,
      {.key = "land.things",
       .doc = "GPU milliseconds a frame for putting stones and plants into the traced scene; if it takes "
              "longer, they are painted from nearer on. 0: whatever it takes.",
       .range = Range{0, 20}},
      &S::land, &LandSettings::standsMs);
  add(r, {.key = "land.trees", .doc = "The forest."}, &S::land, &LandSettings::trees);
  add(r, {.key = "land.horizon", .doc = "Trees that the land hides are left out. The picture is the same without; for tests."}, &S::land, &LandSettings::horizon);
  add(r,
      {.key = "land.trees-pixels",
       .doc = "So many pixels of the picture a tree has to be large, or it isn't there.",
       .range = Range{0.1, 20}},
      &S::land, &LandSettings::treesPixels);
  add(r,
      {.key = "land.trees-near",
       .doc = "Nearer than this, a bough of a tree of its model's size is drawn with all its needles or leaves, m; 0: none is.",
       .range = Range{0, 40}},
      &S::land, &LandSettings::treesNear);
  add(r,
      {.key = "land.trees-pieces",
       .doc = "Nearer than this, a tree of its model's size is drawn bough by bough, m; 0: none is.",
       .range = Range{0, 60}},
      &S::land, &LandSettings::treesPieces);
  add(r,
      {.key = "land.trees-wind",
       .doc = "Times what the wind does to trees; 0: they stand still.",
       .range = Range{0, 4}},
      &S::land, &LandSettings::treesWind);
  add(r,
      {.key = "land.trees-bounce",
       .doc = "The finest level of a tree that bounced light meets, 0 the finest there is.",
       .range = Range{0, 8}},
      &S::land, &LandSettings::treesBounce);
  add(r, {.key = "land.grey", .doc = "The terrain in plain grey, to judge its shape."}, &S::land, &LandSettings::grey);
  add(r,
      {.key = "land.wait",
       .doc = "Each frame waits until all of the land near the eye is made: for pictures, not for "
              "playing."},
      &S::land, &LandSettings::wait);
  add(r,
      {.key = "land.check",
       .doc = "Compares the land the GPU makes with what the CPU makes of the same recipe, and prints "
              "how far they are apart when the terrain is let go; and what the cook store holds with "
              "what would be made anew. Slow."},
      &S::land, &LandSettings::check);
  add(r,
      {.key = "land.budget",
       .doc = "GPU milliseconds a frame, at 60 a second, for making land that is newly near; three times as many while "
              "much of what is in view is missing.",
       .range = Range{0.2, 20}},
      &S::land, &LandSettings::budgetMs);
  add(r,
      {.key = "land.memory",
       .doc = "MiB of GPU memory for the land near the eye. When it is full, what hasn't been of use for "
              "longest goes; if all is needed, everything gets a little coarser. 0: three eighths of what "
              "the GPU has. Read when a terrain is loaded.",
       .range = Range{0, 32768}},
      &S::land, &LandSettings::memoryMb);
  add(r,
      {.key = "land.coarser",
       .doc = "All tiles of the land so many times coarser than the picture asks for: to hold one level of "
              "detail against the next (tools/land-levels.py).",
       .range = Range{0.25, 64}},
      &S::land, &LandSettings::coarser);

  add(r,
      {.key = "wind.plants", .doc = "Plants move in the wind while path tracing."},
      &S::plantsMove);

  add(r,
      {.key = "wind.strength",
       .doc = "Times the weather's wind speed, for plants only.",
       .range = Range{0.0f, 10.0f}},
      &S::plantWind);

  const auto exposure = [&r](const char *key, const char *doc, Range range, float Exposure::*field) {
    add(r, {.key = key, .doc = doc, .range = range}, &S::exposure, field);
  };
  exposure("exposure.adaptation", "How fast the exposure follows the light (1/s).", {0.01f, 100.0f},
           &Exposure::adaptation);
  exposure("exposure.lowest", "EV100 the exposure never goes under.", {-10.0f, 20.0f},
           &Exposure::lowestEv);
  exposure("exposure.highest", "EV100 the exposure never goes over.", {-10.0f, 24.0f},
           &Exposure::highestEv);
  exposure("exposure.bias", "EV brighter than putting the picture's mean at grey would be.",
           {-5.0f, 5.0f}, &Exposure::bias);
  exposure("exposure.highlights",
           "The brightest twentieth of the picture stays under this (white is about 3).",
           {0.1f, 100.0f}, &Exposure::highlights);
  exposure("exposure.shade-lift", "EV the exposure may rise over the open landscape's, in shade.",
           {0.0f, 12.0f}, &Exposure::shadeLift);
  add(r,
      {.key = "exposure.daylight-meter",
       .doc = "Never darker than a light meter's reading in the open, so white clouds stay white."},
      &S::exposure, &Exposure::daylightMeter);
  exposure("exposure.daylight-bias", "EV brighter than that reading.", {-5.0f, 5.0f},
           &Exposure::daylightBias);
  exposure("exposure.glare",
           "The brightest twentieth stays under this whatever the daylight meter says: a low sun "
           "lights the sky far more than the ground.",
           {0.1f, 100.0f}, &Exposure::glare);
  exposure("exposure.glare-fade",
           "EV darker for each halving of that brightest twentieth under a daylit cloud: a sunset "
           "isn't as bright as noon.",
           {0.0f, 1.0f}, &Exposure::glareFade);
  exposure("exposure.night-sight",
           "How far the picture loses colours and favours blue in the dark, as eyes do. 0: a "
           "camera's.",
           {0.0f, 1.0f}, &Exposure::nightSight);
  exposure("exposure.dusk-from", "Daylight (lux) under which the picture darkens toward night.",
           {1.0f, 120000.0f}, &Exposure::duskFrom);
  exposure("exposure.dusk-fade", "EV darker for each halving of the light under exposure.dusk-from.",
           {0.0f, 1.0f}, &Exposure::duskFade);
  exposure("exposure.dusk-most", "Most EV that takes away.", {0.0f, 10.0f}, &Exposure::duskMost);
  exposure("exposure.local-from",
           "Stops a region may be brighter or darker than grey before it is exposed on its own.",
           {0.0f, 10.0f}, &Exposure::localFrom);
  exposure("exposure.local-highlights",
           "Share of what is over that a bright region keeps: less brings back clouds over dark "
           "land. 1: all of it.",
           {0.0f, 1.0f}, &Exposure::localHighlights);
  exposure("exposure.local-shadows", "The same for a dark one: less lifts shade.", {0.0f, 1.0f},
           &Exposure::localShadows);

  add(r, {.key = "eye.on", .doc = "Seen as by an eye standing there (post/eye.h). Off: a camera that meters the picture."}, &S::eye, &Eye::on);
  const auto eye = [&r](const char *key, const char *doc, Range range, float Eye::*field) {
    add(r, {.key = key, .doc = doc, .range = range}, &S::eye, field);
  };
  eye("eye.lighter", "Stops over the screen's white that a white card in the light near by would have.", {-4.0f, 4.0f}, &Eye::lighter);
  eye("eye.open", "The share that the light in the open has in how bright it seems: shade stays shade.", {0.0f, 1.0f}, &Eye::open);
  eye("eye.highlights", "Times white that the brightest twentieth of the picture stays under.", {0.1f, 100.0f}, &Eye::highlights);
  eye("eye.bright-from", "Stops over grey from which a bright region gives way, to fit on the screen. White is 2.5.", {0.0f, 10.0f}, &Eye::brightFrom);
  eye("eye.bright-kept", "What it keeps of what is over that. 1: all of it.", {0.0f, 1.0f}, &Eye::brightKept);
  eye("eye.dark-kept", "The same for a dark one: less lifts shade.", {0.0f, 1.0f}, &Eye::darkKept);
  eye("eye.colour", "How much of the strength colours have in more light than a screen's is given back.", {0.0f, 1.0f}, &Eye::colour);
  eye("eye.white-cool", "How far the eye gets used to light bluer than day's, as in shade. 0: not at all.", {0.0f, 1.0f}, &Eye::whiteCool);
  eye("eye.white-warm", "The same for warmer light, as of a low sun.", {0.0f, 1.0f}, &Eye::whiteWarm);
  eye("eye.white-open", "The share that sky and sun in the open have in what is taken for white.", {0.0f, 1.0f}, &Eye::whiteOpen);
  eye("eye.white-pace", "How fast the eye gets used to a colour of light (1/s).", {0.001f, 10.0f}, &Eye::whitePace);
  add(r, {.key = "screen.white", .doc = "cd/m^2 that white has on this screen.", .range = Range{10.0f, 1000.0f}}, &S::screen, &Screen::white);

  add(r,
      {.key = "sky.cloud-skylight",
       .doc = "Times the sky's light in grown clouds: 1 is what the atmosphere gives, more turns "
              "their shade toward the sky's color.",
       .range = Range{0.0f, 8.0f}},
      &S::cloudSettings, &CloudSettings::skylight);
  add(r,
      {.key = "sky.cloud-loop-fade",
       .doc = "Seconds the end of a cloud series takes to dissolve into its start.",
       .phase = Phase::Load,
       .why = "read when the clouds load",
       .range = Range{0.1f, 600.0f}},
      &S::cloudSettings, &CloudSettings::loopFade);
  add(r,
      {.key = "sky.cloud-spread",
       .doc = "How unevenly clouds lie over tens of kilometers, around what the weather asks for: "
              "0 is the same amount all over.",
       .range = Range{0.0f, 4.0f}},
      &S::cloudSettings, &CloudSettings::spread);
  add(r,
      {.key = "sky.cloud-peaks",
       .doc = "How much high land draws heaped clouds over it by day. 0: they lie as it happens.",
       .range = Range{0.0f, 1.0f}},
      &S::cloudSettings, &CloudSettings::peaks);
  add(r,
      {.key = "sky.cloud-spread-size",
       .doc = "How far apart (m) thick and clear stretches of sky are, about.",
       .range = Range{5000.0f, 400000.0f}},
      &S::cloudSettings, &CloudSettings::spreadSize);
  add(r,
      {.key = "sky.cloud-kinds",
       .doc = "Most skies of one height in memory at once; the likest of them stand in for the "
              "others. Each takes about 0.7 GB.",
       .range = Range{1, 8}},
      &S::cloudSettings, &CloudSettings::kinds);
  add(r,
      {.key = "sky.cloud-change",
       .doc = "Seconds a sky takes to sweep over a stretch of land in another's place when the "
              "weather changes.",
       .range = Range{1.0f, 7200.0f}},
      &S::cloudSettings, &CloudSettings::change);
  add(r,
      {.key = "sky.cloud-eddies",
       .doc = "Turbulence in grown clouds finer than the grid they grew on, seen up close: times "
              "what eddies there would do.",
       .range = Range{0.0f, 4.0f}},
      &S::cloudSettings, &CloudSettings::eddies);
  add(r,
      {.key = "sky.cloud-block",
       .doc = "One pixel of every block x block is marched a frame, each in its turn: 1, 2 or 4.",
       .range = Range{1, 4}},
      &S::cloudSettings, &CloudSettings::block);
  add(r,
      {.key = "sky.cloud-looks",
       .doc = "Times a second each pixel's clouds are looked at, at 60 frames a second and more; "
              "slower frames do no more work each. Fewer is faster and slower to settle after a turn.",
       .range = Range{1.0f, 240.0f}},
      &S::cloudSettings, &CloudSettings::looks);
  add(r,
      {.key = "sky.cloud-rest",
       .doc = "Times that is halved, at most, where clouds are even and change little: edges, and "
              "what comes into view, keep all of it. 0: looks everywhere alike.",
       .range = Range{0, 3}},
      &S::cloudSettings, &CloudSettings::rest);
  add(r,
      {.key = "sky.cloud-far",
       .doc = "High clouds seen from far below have a picture of their own, looked at less often. Off: "
              "they are marched with the others."},
      &S::cloudSettings, &CloudSettings::far);
  add(r,
      {.key = "sky.cloud-far-looks",
       .doc = "Times a second each pixel of that picture is looked at.",
       .range = Range{0.5f, 240.0f}},
      &S::cloudSettings, &CloudSettings::farLooks);
  add(r,
      {.key = "sky.cloud-steps",
       .doc = "Most steps along a view ray through grown clouds. Too few cut far clouds off.",
       .range = Range{64, 2048}},
      &S::cloudSettings, &CloudSettings::steps);
  add(r,
      {.key = "sky.cloud-stride",
       .doc = "Times how far apart the view rays' steps in clouds are. More is faster, and grainier "
              "seen from above and at thin edges.",
       .range = Range{0.25f, 4.0f}},
      &S::cloudSettings, &CloudSettings::stride);
  add(r,
      {.key = "sky.cloud-ray-steps",
       .doc = "Samples a pixel of the shadows grown clouds cast through the haze, and so of the "
              "beams between them. 0: none.",
       .range = Range{0, 256}},
      &S::cloudSettings, &CloudSettings::raySteps);
  add(r,
      {.key = "sky.cloud-light-cell",
       .doc = "The light in grown clouds is kept in cells at least this wide (m). Read when they load.",
       .range = Range{1.0f, 200.0f}},
      &S::cloudSettings, &CloudSettings::lightCell);
  add(r,
      {.key = "sky.cloud-light-rate",
       .doc = "Times a second the light inside moving clouds is gone over, at any frame rate. More "
              "follows faster and costs more.",
       .range = Range{0.1f, 60.0f}},
      &S::cloudSettings, &CloudSettings::lightRate);
  add(r,
      {.key = "sky.cloud-light-memory",
       .doc = "Passes the light inside moving clouds remembers. More is smoother and lags.",
       .range = Range{1, 512}},
      &S::cloudSettings, &CloudSettings::lightMemory);

}

} // namespace meridian::control
