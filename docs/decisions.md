# Why things are as they are

Newest last. Each entry: what was chosen, why, what was tried and dropped, the measurements. Search here before trying
something again.

Entries about parts that no longer exist (the first renderer, voxel trees, probes, shadow cascades, the clouds made of noise)
are under the git tag `before-cleanup-2026-12-24`; older entries here still mention some of them in passing.

## Summer haze (2026-11-19)

- **Summer haze (2026-11-19)**: the game sets a summer Mie aerosol for
  the Swiss Plateau / Napf (`summerHaze(aod, H)` in main.cpp). Presets:
  `--haze summer` (AOD(550) 0.10, H 0.5 km; replaced 2026-11-21 by the boundary layer, last entry "Haze as a boundary layer"), `--haze
  summer-hazy` (AOD 0.2, H 1.5 km), `--haze clean` (Bruneton's very clean
  defaults, ~0.004/km, visibility ~300 km). The engine defaults stay
  Earth-clean and parametric. The derivation below is for summer-hazy;
  summer follows it with its own numbers.
  - Boundary layer: the convective boundary layer over the Plateau
    (Payerne, 491 m) peaks at 1200-1500 m above ground in May-August
    (Collaud Coen 2014), so its top is ~2 km above sea level; Swiss sun
    photometers measure an AOD scale height of 1-2 km and monthly mean
    AOD(500 nm) from 0.05 in winter to 0.3 in summer (Ingold 2001).
    Scale height 1.5 km.
  - Extinction: take a boundary-layer AOD(550) of 0.2 (summer means ~0.26
    after the Angstrom shift to 550 nm include free-troposphere and dust
    events). With an exponential profile, AOD = beta(ground) * H, so
    beta = 0.2 / 1.5 = 0.133/km at the Plateau floor (0.5 km). Koschmieder
    (V = 3.912 / beta_total, 2% contrast threshold; Rayleigh adds
    0.0116/km at 550 nm): ~27 km visibility on the Plateau, and
    0.133 * exp(-0.85 / 1.5) = 0.075/km, ~45 km, on the Napf ridges
    (1.35 km), which is OPAC's "continental average" (0.075/km, 35 km at
    80% RH). Hazy but clear: ridges 5-15 km away at that level keep exp(-0.087 d), 65-27%, of their contrast.
  - Altitude reference: the atmosphere's density is exp(-y / H) with y
    above sea level (atmospherePosition), so the coefficient passed is the
    sea-level value 0.133 * exp(0.5 / 1.5) = 0.186/km. Density is highest
    in the valleys and falls through the camera's altitude; above ~3 km the
    view looks down onto the haze layer.
  - Optics (OPAC continental average, 550 nm): single-scattering albedo
    0.925, asymmetry g 0.703 (g = 0.7), Angstrom exponent 1.42 for
    500-800 nm and 1.11 for 350-500 nm, applied at the 680/550/440 nm the
    RGB coefficients stand for: extinction x {0.740, 1, 1.281}. The haze
    is bluer than gray, as aerosol of mostly sub-micron particles is.
  - Effect: noon sky is paler (top-of-frame blue/red 1.51 vs 2.33 clean)
    and the region around the sun brighter (g 0.7). That read as too
    grey: on a real hazy summer day the zenith stays clearly blue and the
    haze sits low. A first milder try (AOD 0.15, H 1.2 km) still greyed
    the sky (noon blue/red 1.63).
  - summer (default): AOD(550) 0.10, inside Ingold's summer range, with
    H 0.5 km. What greys the zenith is the aerosol above the camera, and
    an exponential profile cannot have the real layer's well-mixed body
    and sharp top, so the scale height is a deliberate, perceptual
    deviation from the ~2 km CBL: it keeps the haze in the valleys the
    view looks across. beta = 0.2/km at 0.5 km, 0.13/km at the Napf's
    valley floors (0.7 km, V ~27 km), 0.037/km on the ridges (V ~80 km);
    sea-level coefficient 0.2 * exp(0.5 / 0.5) = 0.544/km. The aerosol
    column above the summit is 0.017 (summer-hazy 0.11).
  - Measured (2560x1440 captures, summit at 1.41 km): zenith blue/red
    1.98 (clean 2.11, hazy 1.58) with the default sun, 1.59 with a
    74-degree sun 16 degrees off the zenith (clean 1.91, hazy 1.24). Ridges
    5-15 km away (rows 745-810 of the far-horizon view): Laplacian std
    0.063 (clean 0.141, hazy 0.046), so their fine contrast is cut by
    55%. Tried and rejected: H 1.0 (zenith 1.81), H 0.7 (1.89), AOD
    0.08 with H 0.7 (1.93, less ridge fade).
  - Hess, Koepke, Schult 1998, "Optical Properties of Aerosols and Clouds:
    The Software Package OPAC", BAMS 79(5), Table 3:
    https://lweb.cfa.harvard.edu/hitran/HITRAN2012/Aerosols/papers/hess_opac_1998.pdf
  - Collaud Coen et al. 2014, "Determination and climatology of the
    planetary boundary layer height above the Swiss plateau", ACP 14:
    https://acp.copernicus.org/articles/14/13205/2014/
  - Ingold, Matzler, Kampfer, Heimo 2001, "Aerosol optical depth
    measurements by means of a Sun photometer network in Switzerland",
    JGR 106, doi:10.1029/2000JD000088
  - Koschmieder 1924 visibility relation (V = -ln(0.02) / beta):
    https://en.wikipedia.org/wiki/Visibility#Meteorological_visibility

## Curvature: display warp (2026-11-19)

- **Rasterized positions bend; the world stays flat.** Every vertex
  (terrain, clusters, blended) drops by d^2 / 2R below the camera (d =
  horizontal distance, R = Atmosphere bottomRadius), so far terrain sinks
  under the horizon and meets the atmosphere's spherical ground, and
  objects stay on the ground they stand on at any distance. The common
  "fake curvature" vertex shader trick, applied to everything drawn.
  Lighting, the TLAS query and the heightfield march keep running in the
  flat world, where the BLAS/TLAS and the heightfield live: varyings carry
  the flat camera-relative position (so normals from its derivatives and
  shadow ray origins are unwarped); aerial perspective and the
  atmosphere lookups at the surface (sun transmittance, sky luminance)
  use the displayed one, since the flat point lies d^2 / 2R too high in
  the spherical atmosphere (+196 m at 50 km). That fix is subtle: summit
  and sunset views change by under 0.04/255 mean in any band, under 30
  pixels by more than 4/255 (the displayed point's up also tilts by d/R,
  so near terrain shifts by noise-level amounts too). Rejected: a real spherical world (every system, the TLAS
  and gameplay would need it, for a 15 km map where the drop is 4.4 m at
  7.5 km).
  - https://frozenfractal.com/blog/2025/12/12/around-the-world-28-scaling-up/
  - https://leadwerks.com/community/blogs/entry/2595-terrain-deformation
- **Motion vectors:** the previous clip position warps with the previous
  camera, so the warp moving with the camera reprojects correctly (high
  overview at 50 m/s: Laplacian ratio motion/still 0.857, Task 5 0.858).
- **Culling** tests displayed bounds. Spheres drop by the drop at their
  nearest horizontal distance and grow by the difference to the drop at
  their farthest (conservative: every point drops between the two);
  occlusion against last frame's pyramid uses last frame's camera for the
  warp. Terrain boxes: min lowered by the drop at the farthest corner, max
  by the drop at the nearest point. LOD selection (CDLOD ranges, cluster
  error) stays on flat distances, matching the geomorph.
- **Measured** (Debug, 2560x1440): from the summit (-359, 1408.7, -465)
  the skyline drops ~5-6 px (median row 721 -> 726/727 at pitch 0, the
  true horizon is ~23 px below center, hidden by terrain), no step or gap.
  Near-field mean difference vs flat 0.07/255 (ground) and 0.08/255
  (`--scatter 3000`), mostly the exposure shift from the changed horizon.
- **Quadtree root raised from level 14 (262 km) to 16 (1049 km).** The
  262 km root ended ~131 km out, which sank inside the true horizon
  (sqrt(2Rh): 235 km at 4.35 km altitude) and showed as an edge against
  the atmosphere's ground from ~5 km up. Level 16 reaches the horizon up
  to ~20 km altitude. Cost: ~60 more coarse nodes drawn (ground view 393
  -> 455 of 8192), selection +0.01 ms, scene pass unchanged within noise;
  the summit and full-ground views are bit-identical (the extra
  terrain is behind the horizon there). Level-0 indices now need 16 bits,
  so nodes are two uints ((level | x << 5), z); the root's sub-sample
  shift is added after the node offset, since at ~524 km float rounds it
  to 3 cm.

## Sun glare: energy-conserving multi-scale bloom (2026-11-20)

- Problem (user feedback): the sun reads as a small, hard circle. Its
  size is right (`sunAngularRadius` 0.00465 rad, 0.53 deg); a real sun
  looks bigger and edgeless because the eye's and lens's point spread
  function spreads its luminance (~1e5 times the sky's) into a glare,
  and the engine had no glare at all.
- Options: (1) threshold glow: not physical, makes bright surfaces
  hazy; (2) energy-conserving multi-scale bloom (Jimenez 2014, "Next
  Generation Post Processing in Call of Duty: Advanced Warfare"; UE's
  default bloom, Unity HDRP, Godot, Bevy): a downsample chain with a
  13-tap filter and a tent upsample that mixes the levels, a sum of
  Gaussians with a heavy tail, ~0.1 ms; (3) FFT convolution with a
  measured PSF (UE Convolution Bloom): the most faithful, ~1-2 ms and
  much more code; (4) physically-based glare with streaks (Spencer et
  al. 1995, Ritschel et al. 2009 temporal glare): the eye's corona and
  ciliary streaks, a look choice on top of (2) or (3).
- Choice: (2), no threshold, energy-conserving: `output` =
  mix(output, bloom, intensity), so a fraction of every pixel's energy
  moves into the kernel. The sun's FP16-capped value (sky.frag
  `kMaxExposedLuminance` 60000; measured 57888 at a high sun, where the
  physical pre-exposed value is ~4-5e4, so the cap barely binds) is
  enough: 1.5% of it spread over the chain still clips a wide core, so
  the disk outline disappears at noon; at dusk the reddened, dimmer
  sun keeps a visible disk with a small halo. Ordinary surfaces lose
  only `intensity` of their contrast.
- Where: after the upscaler on the display-sized `output` (the glare is
  wider than any upscaler footprint and must not be fed into its
  history), before the luminance histogram, so the auto-exposure meters
  the frame the eye sees. Half-display RGBA16F mip chain, 8 levels at
  1440p (down to 10x5).
- Tuning (`Bloom` in renderer.h, `--bloom INTENSITY SCATTER`): intensity
  0.015, scatter 0.7 (level weights (1 - s) s^k). 0.02 gave a slightly
  larger glare but dropped the start view's Laplacian std 2.2%
  (0.1338 -> 0.1308); 0.015 drops it 1.6% (-> 0.1316), within the 2%
  budget (1.7%, 0.1393 -> 0.1369, with the terrain POM and micro
  shadows).
- Cost: bloom pass 0.12 ms at 2560x1440 (RTX 4080, Release).

## Weather state and wind (M4 clouds, 2026-11-19)

Spec: `docs/superpowers/archive/specs/2026-11-19-clouds-weather-design.md`.

- **Weather state** (`weather.h`): coverage, type (0 stratus/overcast ..
  1 cumulus, above 1 reserved for cumulonimbus), precipitation (carried,
  unused in M4) and the 10 m wind (direction it blows toward, speed,
  gustiness). `Weather` blends to a target with a smoothstep (value and
  slope continuous, so C1 with the steady states around it); the wind
  direction turns along the shorter arc by angle (a vector lerp passes
  through zero on a reversal). Presets: clear (coverage 0), fair (0.35,
  cumulus, 3 m/s; the default), broken (0.65, type 0.6, 6 m/s), overcast
  (1.0, stratus, 8 m/s).
- **Determinism:** `update` takes the absolute game time; the wind offset
  and travel integrate in fixed 0.25 s substeps (midpoint rule) and are
  extrapolated from the last substep to the exact time with the same
  midpoint velocity, so offsets are continuous and the state at a substep
  time is bitwise the same for 1, 4 or 60 updates per game second or a
  600x time-lapse (tested). Blends are analytic in game time.
- **Fronts (Approaches 2):** a change is born on a front line perpendicular
  to the current wind, 60 km upwind of the world origin, and crosses the
  world at wind speed. The state at p is the history sample whose travel
  (integral of the 10 m speed) is the current travel minus p's downwind
  distance from the line, blended between neighbours; upwind of the line
  the current state, beyond the history the oldest sample. Calm wind stops
  travel (no division by speed anywhere), so the weather on the ground
  stays where it was. History: one sample per 1 km of travel, 256 samples
  (~255 km, the spec's ~250 km: the weather map window plus the horizon
  from 5 km up), kept oldest first in a fixed-capacity vector (dropping
  the oldest moves 4 KB once per km, and the GPU gets one contiguous
  array). The GPU copy stores travel relative to now (<= 0) so float
  precision doesn't degrade as total travel grows; `weatherAt`
  (weather.glsl) binary-searches it with the same rule.
- **Wind profile (Approaches 5):** speed by the neutral-stability power
  law from 10 m (exponent 1/7, altitude clamped to >= 1 m); direction
  veers clockwise seen from above with altitude (Ekman spiral, northern
  hemisphere) linearly from 0 at 10 m to 0.35 rad (20 deg) at 1 km, the
  top of the boundary layer, constant above. Both are time-invariant, so
  the offset at any altitude is the 10 m offset scaled and rotated the
  same way and only one integral is stored. The GPU `Wind` block (this
  frame's and last frame's, for motion vectors) carries direction, speed,
  gustiness, the 10 m offset, the gust phase and the profile constants;
  `gust` is value noise in 40 m cells carried by the 10 m wind, evolving
  along a phase (0.25 cells per game second, periodic every 256 cells so
  the wrap is seamless), amplitude = gustiness. Altitude means above the
  ground for vegetation and above sea level for clouds.
  - Ghost of Tsushima wind: https://gdcvault.com/play/1027350/Blowing-from-the-West-Simulating
  - UE WindDirectionalSource: https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/WindDirectionalSourceComponent
  - Power-law wind profile (1/7 for neutral stability): https://en.wikipedia.org/wiki/Wind_profile_power_law
  - Ekman spiral: https://en.wikipedia.org/wiki/Ekman_spiral

## Cloud blue fringes (2026-11-20)

User report: blue dashed outlines along cloud undersides. Seen from above
at sunset (`1119 5500 -431 -1.55 -0.2 --sun -0.998 0.05 0.03 --weather
broken`) as saturated dark-blue texels where a lit cloud top meets the
dark underside of a cloud behind it. Both Catmull-Rom filters overshoot
there: the composite's 4x4 upsample, and the resolve's history after the
variance clip (a box of mean +- 2 sigma reaches below zero at such
edges). A channel below zero was clamped on its own, which left the
blue one.

- **Choice:** the composite clamps its Catmull-Rom result to the range of
  the central 2x2 texels (where it uses Catmull-Rom; the bilateral
  bilinear fallback can't overshoot), and the resolve clamps the history
  to >= 0 after the clip instead of before it. The fringes are gone in the
  view above; flicker and turn sharpness as in "Cloud march sub-texel
  jitter" (measured with both).

## Opaque clouds hide the sun disk (2026-11-20)

The sun disk (clamped to 60000 exposed, ~1e5 times the sky) showed
through thick cumulus and overcast: the march stops once the
transmittance falls below `kOpaque` (0.01) and kept that residue, and
60000 x 0.01 still tonemaps to white. The early-out now sets the
transmittance to 0 (the dropped in-scattering is under 1%). Broken
weather time-lapse with the sun behind a cloud (`1119 1356 -431 0.895
0.70 --weather broken --time-scale 60`, frame 12 of 20-frame steps): max
value around the sun 0.988 -> 0.675; overcast: the disk is gone. Thinner
cloud edges (transmittance above 0.01) still pass a dimmed disk, as real
thin cloud does.

## Exposure keeps the highlights (2026-11-21)

Mean-log metering alone raised the exposure as foliage got darker (crown
sky visibility): the forest edge's sky and clouds went to OKLCh L 0.92 /
0.96, where the Chlorophyll frames hold sky at 0.72-0.82 and cloud tops at
~0.87. exposure.comp now also finds the histogram's 95th percentile and
never lets it map above 2.0 pre-exposed (AgX white is ~3): the target is
the darker of the mean-to-grey EV and that bound. Views with plenty of
sky are unchanged (start view p95 0.69, image diff 0.008/255); the forest
edge goes 0.26 EV down (EV100 10.55 -> 10.81): image L mean 0.56 ->
0.53, foliage L median 0.42 -> 0.40 (references 0.50-0.55, 0.32-0.42).
A bound of 1.4 took 0.75 EV and left the image at L 0.46, darker than
every reference. Cost: one comparison per bin in a one-thread pass.

## Terrain shadow-height map (2026-11-21)

- **Problem:** every terrain and object fragment marched the height
  pyramid toward the sun (`terrainOccludes`); at a terrain-filled view that
  was ~1.3 ms of the early scene pass, more at a low sun.
- **Choice:** a shadow-height (horizon) map. For a sun of horizontal
  direction d and elevation E, a point p is lit by the terrain iff p.y >=
  h(p.xz), h(x) = max over t > 0 of H(x + t d) - t tanE. Along a line toward
  the sun with samples a_k this is max_{a_k < a}(H_k + a_k tanE) - a tanE:
  a prefix max, so one line sweep gives every texel on it (Max 1988 horizon
  mapping keeps a horizon angle per texel and direction; with one sun
  direction it collapses to one height; Timonen & Westerholm 2010 sweep
  height fields along lines the same way). Built by terrain_shadow.comp:
  2048^2 RG32F texels of 4 m (8.2 km) in a sun-aligned window texel-snapped
  around the camera; one 256-thread workgroup per line, exact bilinear
  heights every 2 m in the window and every 4 m upstream as far as the
  terrain's relief / tanE (at most kShadowRayLength) into shared memory,
  per-thread chunk maxima, a Hillis-Steele prefix max over the threads,
  then a second chunk walk writing every second window sample (strictly
  upstream samples only, so a receiver never shadows itself). Each texel
  stores h and the winning occluder's distance t*. Receivers
  (`terrainShadowVisibility`, lighting.glsl) fetch it bilinearly and return
  clamp((y - h) / max(w, 0.05) + 0.5, 0, 1), w = t* 2 tan(sun radius) /
  cos^2 E (the occluder line's height change across the sun disk): a
  deterministic penumbra instead of the per-pixel disk-sampled march.
  `traceSunVisibility` now returns objects x terrain. Outside the window or
  with the sun under 1 degree the march stays.
- **Rebuild:** the build costs 0.43 ms at the default sun and 0.79-0.91 ms
  at 2.9 and 1.5 degrees (longer upstream lines), over the 0.15 ms budget
  for every frame, so it rebuilds only when the sun turns more than 0.02
  degrees or the camera moves more than 1 km from the window centre (like
  the far shadow map). A capture with an always-rebuilt map and one with the
  gated map match exactly (diff 0.0000).
- **Measured** (Release, 2560x1440, `--aa taa`, rt shadows; before ->
  after, terrain shadow pass 0 in steady state): terrain-filled `1119 1420
  -431 -1.55 -0.6`: GPU 5.92 -> 5.48 ms, scene early 4.14 -> 3.70 (diff
  0.056/255); start view: 5.80 -> 5.59, 2.88 -> 2.79 (0.011); sunset `--sun
  0.9 0.05 -0.4` (2.9 deg): 7.70 -> 7.31, 5.49 -> 5.00 (0.055); same at 1.5
  deg (`--sun 0.9 0.026 -0.4`): 7.96 -> 7.34, 5.60 -> 5.14 (0.041). Ridge
  shadows land in the same places, no acne or banding. Terrain sun
  visibility still costs ~0.8 ms of the terrain-filled view's scene early
  (all of it off: 2.88): the TLAS query for object shadows on the terrain
  and the receiver's heightfield lift (`terrainHeight`,
  `terrainCellAbovePlane`) remain; the map fetch alone is ~0.3 ms.
- **Culls read it too:** cluster_cull.comp's per-cluster and
  voxel_bricks.comp's per-brick terrain sun test compare the map's soft
  visibility with their disk sample's hash (the same penumbra on
  average), so the pass now runs first in the frame, before any cull.
  Start view `cull clusters` 0.20 -> 0.10 ms, forest edge with `--trees`
  `cull early` 1.76 -> 1.52 (diff 0.006/255). gi_probes.comp still
  marches; below 1 degree the march remains (backlog).
- Sources:
  - N. Max, "Horizon mapping: shadows for bump-mapped surfaces", The
    Visual Computer 4(2), 1988
  - V. Timonen, J. Westerholm, "Scalable Height Field Self-Shadowing",
    Computer Graphics Forum 29(2) (Eurographics 2010)
  - Parallel prefix scan: Hillis & Steele 1986; Blelloch 1990

## Haze as a boundary layer over the valley floor (2026-11-21)

The default `summer` haze is now an aerosol layer anchored at the terrain:
the Mie density is `exp(-h / H)` cut by a smoothstep top, plus a thin
free-troposphere background (`Atmosphere::mieLayerTop`, `mieLayerFade`,
`mieBackground`, `mieBackgroundScaleHeight`; `sampleMedium` in
atmosphere.glsl, so every LUT and the aerial perspective follow). Engine
defaults (top 0, background 0) are the old plain exponential, so other
planets and `clean` / `summer-hazy` are unchanged.

- Layer (main.cpp `summerLayerHaze`): floor = 5th percentile of the
  terrain heights (Napf: 0.75 km), top 1.2 km above it (1.95 km, the
  Plateau's summer convective boundary layer, Collaud Coen 2014), fade
  0.25 km, H 2 km inside (near well mixed); AOD(550) 0.03 in the layer
  plus a background (H 2 km, not cut by the top) of 0.01 above the top and
  ~0.008 inside, ~0.05 over the floor in all: a clean summer day after a
  front, the low end of Ingold 2001's Swiss range. The sweep's AODs below
  are labelled the same way (layer + background above the top). Same OPAC continental optics as before.
- Why so little aerosol: dark shadows 1-3 km away are lifted by single
  scattering in proportion to the optical depth of the path alone, not
  to where the aerosol sits. At the forest overview (`700 1450 -400
  -1.55 -0.5 --trees`, image L p5 / shadow hue L 0.15-0.3 and 0.3-0.42):
  old summer 0.347 / 240, 217; the first try, AOD 0.10 in a 0.45 km
  layer over the floor, made it worse, 0.370 / 245, 229 (the views look
  down into the valleys, where it concentrates the haze); AOD 0.05 + 0.02
  in a 1.2 km layer 0.320; 0.03 + 0.02 0.309; 0.03 + 0.01 (chosen) 0.300
  / 207, 179; clean 0.246 / 190, 162; Chlorophyll aerials 0.13-0.23 /
  136-147. The rest of the gap is not haze (exposure meters this dark
  frame 1.4 EV brighter than the meadow; forest shadow ambient, backlog
  "Sky occlusion").
- High overview (`1119 4354 -431 -1.55 -0.35`): p5 0.341 -> 0.324 (clean
  0.295); the sharp top shows as the haze sitting in the valleys. Ground
  views: zenith blue/red unchanged (3.55 at the open view), horizon haze
  kept; sunset view unchanged in character. Atmosphere pass 0.02 ms
  before and after.

## Megascans Trees (card leaves) from Unreal replace the Megaplants (2026-11-21)

*The import path stands; the card leaves are superseded by "Tree leaves as opaque geometry, traced from the atlas" (2026-11-22).*

The Megascans Trees packs (Black Alder, European Beech; Fab, Unreal only)
are what the Chlorophyll frames look like up close: card leaves on an 8K
atlas, scanned bark, several variants per kind (Forest, Field, Sapling).
They are exported headless from the user's Unreal project
(`tools/unreal/export_trees.py`, geometry glTF + the Summer textures as
PNG), turned into textured glTFs by `tools/unreal/cook_ready.py` and
cooked with `meridian-cook --tree` (docs/assets.md, "Megascans Trees from
Unreal": channel layouts, slot order, measured normal convention).

- **No material bake.** Unreal's glTF exporter bakes nothing headless;
  the MA_Foliage inputs are rebuilt from the textures instead: base
  colour + Mask R as alpha (alpha test), Mask G roughness, metallic 0,
  Mask B (translucency) averaged over the leaf texels into the
  material's diffuse transmission (0.35 x 0.42 for the alder, 0.35 x 0.62
  for the beech), the normal map as is (it is already OpenGL: measured
  by the sign of its curl against a known-GL map; flipping it, the first
  attempt, made bark look melted and lit from below), and Unreal's
  texture colour adjustments (the beech atlas: brightness 0.9, hue -5
  degrees, in linear HSV as Unreal applies them), which the PNG exporter
  leaves out. Impostor slots are dropped: the voxel tier replaces them.
- **Every variant is a prototype** (main.cpp `addUnrealTrees`, equal
  shares within a species): forests 60% beech Forest_01-08, 25% hornbeam
  Forest_01-10, 15% alder Forest_01-09 (27 prototypes); lone trees 50%
  alder Field_01-05, 30% hornbeam Field_01-04, 20% beech Field_01 (10);
  saplings in equal parts beech 01-04, hornbeam 01-08, alder 01-06 (18)
  in a new layer 12 under the canopy (15 m footprint,
  150 m draw distance, not in the far field). The pick is the placement
  hash, so it is stable per instance. The Megaplants stay the fallback
  when no Megascans Trees are cooked.
- **Voxel tier:** the far-field and prototype-voxel bakes alpha-test the
  cards (`farfield_bake.comp` confirms a candidate hit only above the
  material's cutoff; masked BLAS geometry is non-opaque), so distant
  crowns stay see-through, not solid blobs (forest-edge hill at
  300-800 m, alder-only capture).
- **Texture encode cache:** a species' variants share their maps, so
  the tree cook caches KTX2 encodings by image content in
  `<species>/.ktx2-cache` (first tree ~90 s, the others ~20 s).
- **Measured** (Release, 2560x1440, `--aa taa --trees`, GPU ms):
  Megaplants (same build, Megascans Trees hidden) forest edge 12.43,
  forest overview 11.54, summit view 8.90; alder only (4.5 m forest
  footprint) 7.86 / 10.06 / 9.81 (6 m); beech + alder (6 m forest, 15 m
  saplings) 18.70 / 14.27 / 12.40; with the hornbeam (smaller trees) in
  the mix forest edge 16.28, overview 12.93 (beech + alder forest edge 36.9M triangles; the beech is 48 m tall
  with 0.1-2M triangles per variant, and its voxels (height / 128 =
  0.38 m) switch in only at ~500 m). Release startup with the beech
  ~140 s, 76 s of it building the far field (3.26M level-0 bricks for
  the beech's 53 m crowns).
- **Debug checks** with the beech: two of 37k far-field voxels differed
  only in their octahedral normal bytes across the fold (the same normal,
  or 1.8 degrees apart), so the check now compares normals by angle
  (3 degrees, about 2 steps where the encoding is coarsest); two of 2852
  far shadow texels put the first 0.5-opacity point a tree later (659 m)
  where a sun ray's opacity creeps along 0.5 through sparse crowns, so
  that check allows 1% of such texels, as it already did for hit/empty
  mismatches.
- **Open:** leaves and bark read silvery in backlit and sky-lit views.
  Not the metallic channel (B is 0; an explicit `metallicFactor` 0 A/B
  changed the image by 0.0002 MAE) and not the albedo (the alder's leaf
  texels average sRGB (0.22, 0.26, 0.08), the colour of the reference's
  crowns). It is specular: our F0 is a fixed 0.04, MA_Foliage's
  Specular 0.2-0.3 is F0 0.016-0.024, and Unreal's leaves are glossier
  still (Constant Roughness Leaves 0.2), so the sheen there is held
  down by the lower F0 and its specular occlusion. Next:
  `KHR_materials_specular` (specularFactor 0.4-0.6) in model.cpp and
  mesh.frag; beech triangle budget and far-field build time.

## TAA stability over sharpness (2026-11-22)

The user's G19 complaint (smear, jitter, shimmer in motion) is mostly
instability, and they prefer a stable image to a sharp one. Measured with
`tools/motion-clarity.sh` (same pose reached on frame 120 and 121 while
moving: their mean difference is the jitter; frame 120 against the still
is the error; 2560x1440, Release): a still camera differs by ~1.2/255
between frames, a moving one by 8-16 under our TAA and 8-9 under DLSS
DLAA, which is also sharper when still, so the resolve, not only the
input, falls short.

- Tried on the forest edge and the meadow (sideways 5 m/s, turn 1 rad/s):
  - Catmull-Rom (-0.5) history resampling instead of Keys -1: jitter
    -4..-19%, still image unchanged. Keys -1's overshoot compounds every
    frame in motion (the moving frame had up to 1.8x the still's Laplacian)
    and the variance clip turns it into flicker.
  - The 3x3 jitter-aware reconstruction of the current frame (Gaussian,
    sigma 0.47 px, Karis 2014; WIP branch `native`): jitter -16..-23%,
    still 21% softer; at equal still sharpness a plain blur scores the
    same, so it is a softening that buys stability, accepted as such.
  - Motion sharpening off: jitter -3..-7%.
  - Dropped: no motion-raised current weight (worse), variance gamma 1.5
    (error up to +31%).
- Choice: all three kept together as `Effects::stableTaa` (default on;
  `--effects taa-stable=0` and the G panel give the previous resolve):
  jitter -27..-35%, error -10..-22% against the previous resolve, still
  ~21% softer; `aa` 0.20 ms. DLSS DLAA still leads (forest sideways:
  jitter 7.8 vs 9.2, error 6.5 vs 13.5).
- The motion gates' Laplacian minimums (`tools/motion-gates.sh`) were
  anchored to the sharper resolve (not re-run here); the clarity table is
  the gate for this work.

## Tree leaves as opaque geometry, traced from the atlas (2026-11-22)

Status: implemented 2026-11-23 (spec
`2026-11-21-materials-fidelity-design.md` section 2, D1 and D2; plan
`superpowers/archive/plans/2026-11-22-leaf-geometry.md`).

- **Problem:** the Megascans Trees' leaves and decoration are
  alpha-tested cards. Their cut-out edge depends on a texture fetch whose
  mip moves with distance and motion, so under a pixel it flickers even
  under DLAA (moving frames differ ~6x more than still ones, entry
  above). A card's UV box is 85-94% transparent (Black Alder Forest_01:
  6,298 cards, 50k triangles, 61 atlas regions, each a sprig of 3-23
  pieces), so the masked depth prepass also discards most of what it
  draws.
- **Practice:** Epic's Nanite foliage guidance is to cut masked cards
  into opaque geometry (masked Nanite pays programmable raster and
  overdraw; UE 5.7's Nanite Foliage builds on geometric leaves plus
  voxels); tools do it by contouring the alpha, triangulating and
  projecting onto the card (SideFX "Converting alpha cards to opaque
  geometry" with the Trace SOP, Atlas2Mesh, CardCutter, the "Masked
  Material to Nanite" Geometry Script tool). CE: trees fully triangles or
  voxels, only grass and small ground cover alpha tested (baseline F17),
  "alpha grass still smears a little, trees don't" (F16).
- **Choice:** in `meridian-cook --tree`, trace the cooked atlas alpha once
  per material (marching squares at the 0.5 cutoff, Douglas-Peucker ~1
  texel, earcut triangulation), then clip that atlas-space mesh to every
  card triangle through its UVs (Sutherland-Hodgman, repeat tiles for UVs
  outside [0,1]) and map by barycentrics, so leaves follow the card's
  bend; the existing piece split, simplification (leaves ~2 mm, wood
  keeps 1 cm: a 1 cm error polygonizes a 5-8 cm leaf up close, and the
  cluster LOD already simplifies by screen error at distance) and pruning
  follow.
  Leaf and decoration materials become opaque, double-sided, without
  alpha. Rejected: per-card tracing (same result, thousands of traces),
  an offline Houdini/Blender step (outside the cook), tight-fit masked
  cards (overdraw only, the shimmer stays). Megaplants leaves are already
  geometry.
- **Budget:** tracing gives ~150-400 triangles per card against 4-6
  (est.). Frame cost follows the cluster LOD cut, not source triangles;
  memory does not: 55 tree prototypes hold 13.7M triangles at ~110-125 B
  each with cluster data, so 4M per tree (CE's figure, F10) would be
  ~25 GB. Chosen: ~30 prototypes (5 Forest per species, 6 Field, 3
  Sapling per species) and a ~30M total cap (~3.5 GB est.): CE's own
  trade of few dense assets, heavily instanced, over pruning leaves into
  fewer, bigger ones (close-up quality) or keeping 55 at ~60M (VRAM).
  Re-checked on real counts after the first alder and beech trace; if
  ~2 mm outlines don't fit, cut variants before coarsening outlines; past
  that, cluster compression and streaming (VG slice 5).
- **Not solved by geometry:** back faces (G13), leaf material (G15, G18),
  translucency (G3), dapple resolution (G5), forest edge cost (G10), and
  leaves stay flat in their card's plane.
- **Gates:** motion jitter lower than with cards (`motion-clarity.sh`,
  forest edge and interior), crown coverage within 5% from 30 m to the
  voxel switch (baseline on cards first; fallback: area-preserving
  pruning per cluster DAG level, then an earlier voxel switch), forest
  edge GPU ms not above today's, tree memory under the cap.
- **Implemented:** the trace is a filled marching-squares mesh of the
  alpha at the cutoff, simplified by meshoptimizer (planar, absolute
  error), not Douglas-Peucker + earcut: the same outline tolerance, holes
  and nesting for free, no new dependency. Leaf outlines are coarsened
  2 -> 5 mm before pruning leaves to fit a tree's budget. 30 variants
  (assets.md), 28.7M triangles. `meridian-cook --coverage` measures crown
  coverage across the cluster LOD cut.
- **What it took to hold the crowns:** (1) simplification drops disjoint
  leaves, thinning a crown with distance (alder Forest_01 0.62 of its
  full-detail coverage at the voxel switch): each group's simplified
  pieces are scaled about their centres to keep the group's leaf area
  (stochastic simplification's area rule, Cook et al. 2007), at most 4x;
  (2) that move must count as LOD error, or the cut draws scaled levels
  where they are wrong by tens of pixels (sprigs grew into metre-wide
  shards from a 16x cap on, pale plates at 4x); with the move added to
  the group's error, monotonic up the DAG, every traced tree keeps >= 0.95
  of its coverage up to its switch (beech Field_01 0.97 at 169 m,
  Forest_01 0.95 at 345 m) at the cost of a finer cut near the switch
  (beech Field_01 471k triangles at 169 m, cards 225k); (3) the trace
  must keep each card's winding: on cards with mirrored UVs (every beech
  and hornbeam card) the leaves came out wound against their normals,
  double-sided shading then turned the normal away from the camera and
  grazing Fresnel made whole crowns white-blue at distance. Loading also
  exposed MikkTSpace's O(n^2) handling of degenerate triangles (the
  hornbeam's outline slivers): tangent generation skips them.
- **Measured** (Release, DLAA, 2560x1440, main with GI probes, cards
  then traced): GPU ms forest edge 28.5 -> 27.3, interior 11.6 -> 11.5,
  open view toward the summit 19.3 -> 20.1, forest overview 18.0 -> 18.5;
  the overview's crowns are dense instead of sparse cards. Motion
  (`motion-clarity.sh` forest rows): jitter side5 7.55 -> 6.79, side30
  9.38 -> 8.82, turn1 4.40 -> 4.27; error side5 6.20 -> 5.97, side30 7.44
  -> 7.54, turn1 4.51 -> 4.66; the still camera's jitter rises 1.02 ->
  1.35 (sub-pixel opaque leaves under DLAA's jitter; backlog). Debug
  checks pass, 0 validation errors.

## Exposure: shade lift floor (G7, 2026-11-23)

Measured (research/2026-11-23-G7-grey-image.md): mean-to-grey metering
lifted forest views 3.4-4 EV over the open start view (5.5 with GI
probes), so every forest came out at OKLab L ~0.55 with no darks (p5 0.43;
the Chlorophyll frames 0.15-0.24), whatever the canopy did to the light.
`exposure.comp` now also bounds the target from below: never more than
`kMaxShadeLiftEv` = 3 over the EV of an open landscape of reflectance 0.09
lit by `openIlluminance` (sky_irradiance.comp: sun through the atmosphere
and the cloud shadow at the camera, plus the sky with clouds, on
upward-facing ground). An incident-light bound, like a photographer
metering the open light and opening up for shade; it follows the weather
and time of day and never binds at night. Reflectance 0.09 makes the
model agree with the open start view's own meter (13.39 vs 13.56); 0.18
put the bound a full EV lower than the chosen look.

The 3 EV is the user's look choice among emulated caps on the GI interior
(4 EV: L 0.32 / p5 0.18; 3 EV: 0.21 / 0.10, "most photoreal", trunks very
dark). Readable shade at that cap is local exposure's job (follow-up), not
a looser cap. Open views are unchanged (the bound sits ~3 EV under their
meter); forests darken: interior EV100 10.21 -> 10.60, edge 9.57 -> 10.60.
Rejected: percentile-only bounds (a closed canopy with no sunflecks or sky
in view has no bright pixels to anchor on) and per-biome authored clamps
(the light already says how open the place is). Cost: one log2 in a
one-thread pass, a few ALU ops in sky_irradiance.comp.

## Leaf transmission per KHR_materials_diffuse_transmission (#32, 2026-11-23)

The engine imports `KHR_materials_diffuse_transmission` but lit a leaf's
front with the full base colour and its back with base colour x factor.
The extension (Khronos, release candidate) defines the factor as the share
of diffuse light transmitted instead of reflected, and the back's colour as
its own `diffuseTransmissionColor` (factor x texture, default white),
independent of the base colour: diffuse = mix(BRDF(baseColor),
BTDF(diffuseTransmissionColor), factor). Engine-stands-alone principle:
honour the standard the engine imports; asset semantics belong to the cook.

- Engine: `MaterialData`/`GpuMaterial` gain the transmission colour factor
  and texture (model.cpp imports both; the texture shares the material's
  UV transform). mesh.frag scales the front's diffuse colour by (1 - f) and
  lights the back with f x transmission colour (x tint, x (1 - metallic)):
  `addTransmittedSun` / `addTransmittedAmbient` (lighting.glsl), shared with
  the voxels. The diffuse albedo guide is the reflected (1 - f) albedo.
  `addTransmittedAmbient` reuses `addAmbientLight`'s probe sample (`Shading.gi`,
  evaluated toward -N): a second `giSample` cost the voxel trees pass ~1 ms
  on the forest overview.
- Far field: the bake also sums each slot's transmission colour; the
  palette's first half is (reflected rgb = mean base x (1 - f), f), the
  second half (transmitted rgb = mean transmission colour x f, 0). The GI
  scatter albedo is reflected + transmitted. voxel.frag and
  voxel_instance.frag now transmit the sun and ambient through back-lit
  voxels (before: front only), as the clusters do, so the switch matches.
- Cook: sources give "the back transmits t times the base colour" (Unreal's
  translucency in tools/unreal/cook_ready.py, the plants' ORT translucency,
  the 0.35 default). `khrLeafTransmission` (tree.h) re-encodes that exactly:
  base colour x (1 + t), also the transmission colour texture, factor
  t / (1 + t); the front still reflects the source colour, the back
  transmits t times it. Texels whose scaled colour passes 1 clamp (they
  cannot both reflect ~100% and transmit): goldenrods 4.95% of channels,
  clovers 0.55%, poppy 0.45%, the trees <= 0.02%.
- Verified look-neutral (Release, DLAA, 2560x1440, --trees, old binary and
  cooks vs new): OKLab mean L edge 0.303 / 0.303, overview 0.569 / 0.569,
  meadow ground 0.571 / 0.571; overview p5 0.334 -> 0.341 (back-lit voxels);
  mean differences 1.0-1.6/255 (re-encoded textures, voxel back light).
  GPU edge 27.74 -> 27.67 ms, overview 18.57 -> 18.12, ground 20.97 ->
  20.89.
- Calibration (Megascans Trees only): `cook_ready.py` writes t = 1.1, the
  measured transmittance over reflectance of mature beech leaves over the
  visible range (reflectance 5.7%, transmittance 6.4%, EGU2019-6557; young
  spring leaves ~2, PAR ~2 in Pilarski 2008), instead of 0.35 x the Unreal
  translucency mask (0.22 on beech). The textures show summer leaves, so
  the transmission has to be theirs; seasons are a runtime material
  question, not a cook value. KHR factor 0.524, leaf colour x 2.1, clamping
  <= 0.03% of channels. Forest edge (Release, DLAA, 2560x1440): mean L
  0.303 -> 0.361 (default sun), 0.473 -> 0.561 (sun behind, EV100 9.86 ->
  9.87); the canopy shade reads green instead of near-black, backlit crowns
  glow. t = 2 was tried and rejected: lime backlight and trunk B/G 0.37.
- Open: trunks under the canopy take a yellow-green cast from the GI bounce
  (central trunk B/G 0.63 -> 0.47 with GI probes; 0.99 / 0.95 with `--gi
  off` before and after, so the bark and the direct light are neutral).
  Closed-canopy shade light is ~0.62 (Chiao 2000). Whether the probes
  over-saturate the canopy's bounce is for the reference path tracer
  (spec 2026-11-23), not tuned by eye.

## Reference path tracer (2026-11-23)

Spec `superpowers/archive/specs/2026-11-23-reference-path-tracer-design.md`, plan
`superpowers/archive/plans/2026-11-23-reference-path-tracer.md`. Every lighting
question had been judged against photos and measured ranges, which can
reject an outlier but cannot say whether an approximation is right (#32's
trunk tint). Unreal and Unity HDRP ship a path tracer for this; we had the
pieces (TLAS of every placed instance with full-detail BLAS, ray queries,
bindless materials, the heightfield march).

- Approach (user choice among three): a compute path tracer inside the
  renderer (`reference.comp`, ray queries), sharing material evaluation
  with the raster path: mesh.frag's material and terrain functions moved
  to `surface.glsl` behind a `SurfaceInput` (raster output unchanged: mean
  OKLab L equal, pixel differences inside run-to-run noise). Rejected: a
  ray-tracing pipeline (no infrastructure, nothing gained with bindless
  materials) and an offline renderer export (independent of our material
  code but a large exporter; later, to validate materials themselves).
- Scope (user decision): surfaces only. Sky, haze, sun transmittance,
  cloud shadow and the sky capture are the raster path's lookups, used as
  incoming light.
- Path: camera ray jittered in the pixel; closest hit in the TLAS (alpha
  tested, both caster masks) or the heightfield; next-event estimation of
  the sun disk with a TLAS + heightfield shadow ray; the raster BSDF (Lambert
  front, KHR transmission back, GGX with energy compensation), one lobe per
  bounce picked by albedo; Russian roulette from bounce 3, 16 bounces (256
  for the furnace checks: 64 lost 3-5% in a white canopy); misses read the
  sky LUT behind the sky capture's clouds; aerial perspective on the camera
  segment; the raster's occlusion approximations left out.
- Checks: albedo of the primary hits vs the raster albedo capture within 2%
  per cell on the forest edge; white furnace 0.994-0.999, half-transmitting
  leaf furnace 0.995-1.007, sun estimate vs closed form 0.999; noise halves
  from 16 to 64 samples; at 1024 samples 0.07-0.94% noise (2% backlit),
  ~23 ms per sample on the gate views.
- It found an engine bug at once: the DFG table's descriptor binding was
  fragment-only, so compute shaders read 0 and GGX energy compensation
  exploded (~80x on sunlit ground); the binding now includes compute.
- First comparison, forest edge (Release, 2560x1440, `--effects pom=0
  --bloom 0 0`, reference 1024 spp): the shaded central trunk is 0.0175
  with B/G 0.84 in the reference, 0.0373 / 0.61 with GI probes (2.1x
  bright, too green), 0.0282 / 1.00 with GI off. #32's trunk tint is the
  probes' error: they over-brighten and over-saturate the canopy bounce.
  Backlit (`--sun -0.9 0.4 0.15`) the raster canopy is 1.8x too dark and
  trunks 1.2x, so through-leaf light is under-transmitted in the raster.
  Overview albedo: far voxel trees 2-12% brighter in the reference.
- Known differences: the reference terrain is the bilinear heightfield
  without the near detail displacement (raster buries object bases up to
  0.3 m deeper), blended materials trace as opaque, streamed meadow layers
  are absent (`--streamed off` on both sides), the sky in primary misses
  is the 64^2 capture's clouds.

## Terrain march: rays that start on a sample line (2026-11-23)

The reference missed the terrain around the forest interior: the camera
(85, -53) lies exactly on a 2 m sample (odd-metre coordinates do), so at s = 0
`terrainRayDistance` took the cell on the positive side of the boundary; for a
ray toward -x or -z that cell exits at once, which the march reads as an edge
cell (exit 1e30) and solves its bilinear patch over the whole ray: a hit at 0
or a miss. The finest GI level's probe columns (2 m, centres at odd metres)
start every ray there too. Fix: the start is nudged across any boundary it lies
on, as the march already does after each step. A Python twin of the march over
napf.height: 42 of 300 random downward rays from the interior camera and 124 of
300 from the default start disagreed with a 0.25 m brute march, 0 after. Edge
view against the reference: backlit 0.128 -> 0.121 (GI), front 0.069 either way.

## Vertex compression (2026-11-26)

- **Problem:** cluster vertices were 48 B (float position, normal,
  tangent, uv) in the shared vertex pool, the BLAS and every vertex read
  in the mesh, shadow and ray hit shaders. The trees dominate the pool,
  and the trunk-base fade needs one more channel (COLOR_0 alpha).
- **Choice:** a 20 B GPU vertex (`PackedVertex`, vertex_pack.h, five
  uint, std430 stride 20), packed at upload only; the CPU `Vertex` stays
  float (plus a float alpha). Layout: position 3 x snorm16 over the
  mesh's bounds (`MeshInfo` center and half extent; mesh-local, so no
  world-scale precision loss), COLOR_0 alpha unorm16, normal octahedral
  2 x snorm16, tangent octahedral 2 x 15 bit with the bitangent sign in
  bit 31, UV 2 x unorm16 over the mesh's UV range (`MeshInfo` uvOffset,
  uvScale: 64 -> 80 B). One GLSL decode, common.glsl `loadVertex`, read
  by mesh.vert, mesh.mesh, shadow.mesh, lighting.glsl
  `alphaTestCandidate` and ray_hit.glsl; it takes `SceneBuffer` rather
  than a vertex buffer parameter, since glslang refuses to pass a member
  of a readonly block ("cannot drop memory qualifier").
- **Calls accepted by the user:**
  1. The BLAS reads the first 8 bytes as R16G16B16A16_SNORM (stride 20,
     w ignored), with the dequantization in each geometry's
     `transformData` (a BLAS holds several meshes, one geometry each,
     so the TLAS instance transform cannot carry it). The transforms
     live in a host-visible buffer freed after the build.
  2. UV unorm16, not fp16: the fp16 ulp at |uv| = 1 is ~1e-3, 2-4 texels
     on 2k-4k bark. Max |UV| across the cooked trees is 39.5 (beech
     Field_01 Tileable, range 40.52 on a 2048 texture): unorm16 steps
     1.27 texels there (error <= 0.63), fp16 would step 0.031 UV = 64
     texels. Hornbeam Field_03 steps 1.26; the rest less.
  3. Trunk-base fade is a hard cut: base alpha x COLOR_0 alpha against
     the cutoff, no dither (stability over sharpness). Vertex alpha is a
     varying only where a cutout runs: the masked depth prepass
     (mesh.frag ALPHA_MASK && DEPTH_ONLY; the main masked pass uses
     early tests), shadow_masked.frag, `alphaTestCandidate`, and the
     voxelizer's `surfaceAt` (same coverage). mesh.vert (blended) has
     no alpha output.
- **COLOR_0 rules:** the loader reads COLOR_0 alpha (model.cpp). The
  tree cook keeps it only on a fade material (`isFadeMaterial`: MASK,
  single-sided, base colour without alpha; cook_ready.py marks Trunk
  MASK); the Megascans plant import drops COLOR_0 (its wind data would
  cut fronds). A MASK mesh counts as foliage for the voxel switch only
  without vertex alpha < 1, so a faded trunk keeps the wood switch
  height. Of every cooked asset only common_fern_rhdso (MI_rhDso, 2955
  of 3480 vertices under the cutoff) carried MASK + COLOR_0 alpha < 1;
  it is recooked with the 30 trees. A fade material only fades when a
  cooked vertex has alpha < 1: the beech and hornbeam Trunk slots carry
  COLOR_0 alpha 1 everywhere, so they are written opaque without COLOR_0
  (the first recook marked them MASK, which paid the masked pipeline
  and, with no vertex alpha < 1, counted them as foliage). Fading
  Trunks: alder Field_01, Field_04, Forest_03, Forest_04.
- **Measured** (forest edge `--trees`, 2560x1440 DLAA, Release, warm
  caches; main 9146661 with the same cooks except the 9 non-fading
  Trunks still MASK): resident 12124 -> 10959 MiB (-1165), models-loaded
  peak 12860 -> 10644 MiB, far-field peak 12537 -> 11372 MiB; GPU
  24.56 -> 23.96 ms. Trunk MASK against forced OPAQUE (the 4 fading
  alder Trunks, one launch each): 23.96 against 24.17 ms, noise, so the
  base clusters stay in the Trunk material (no split). With `--shadows
  rt` resident is 12730 MiB, GPU 32.34 ms. Validation build (-O3,
  assertions and validation on): 0 errors in both runs, 0 dropped.
- **Look:** the alder fork at 1 m (mesh junctions, decoration over bark)
  shows no hairline seams; the trunk-base cut at 2-6 m is judged by the
  user. kCacheVersion 8 -> 9.

## Exposure: the shade bound holds on the displayed image (2026-11-28)

Under a closed canopy the meter wants more lift than the shade bound allows ("Exposure:
shade lift floor", 2026-11-23): at the relief patch's eye-height forest view (`595.5 989.2
495.3 -0.785 0.0 --sun -0.0714 0.574 -0.816`) the exposure converges to EV100 10.21, the
bound openEv 13.19 - kMaxShadeLiftEv 3 (open ground 71104 lux), and reads 10.43 after the
capture's 120 frames (adaptation 1.5/s from EV 15 leaves 5 %). A grade's `exposureEv`
scales the image in the LUT, after the meter, so the working look's -0.85 EV darkened that
already-bounded interior by another 0.85 EV, near unreadable to walk in.

Practice: Unreal (4.25+) separates a constant exposure compensation from an exposure
compensation curve indexed by the metered average scene EV100, so dark scenes can be
compensated differently from bright ones (dev.epicgames.com "Auto Exposure in Unreal
Engine"; Epic tech blog "How Epic Games is handling auto exposure in 4.25", 2020). Here the
curve needs no new constants: the shade bound is the user's photographic rule (open the
shade up by at most 3 EV), so it should hold on what is displayed. exposure.comp moves the
bound by the grade's exposure (`PostConstants::gradeExposureEv`): a negative grade EV lowers
the bound's EV100 by as much, so a view held at the bound is shown as bright as at grade EV
0, while views the meter puts above the bound (open meadow, aerial) keep the full grade
exposure. Between the two the compensation fades with the metered level (a max, smoothed by
the adaptation). At grade EV 0 nothing changes. Rejected: moving the grade EV into the
meter's compensation (the panel's slider would ease in over a second, and the bound would
still darken), a looser shade bound (the user chose 3 EV; readable shade beyond it is local
exposure's job), and faster adaptation.

Measured (Release, 2560x1440 DLAA, 120 frames, working grade; display luma Y' 0-255):
eye-height forest p50 28.9 on main, 18.4 with the grade before this change, 34.9 after
(p5 9.9 / 7.4 / 17.2; EV100 10.43 / 10.43 / 9.62); start view and relief o4 unchanged by it
(mean |diff| 0.49 and 0.28 /255, within the `--trees` run-to-run floor 0.58); with the
previous grade file it reproduces main (start 0.59, o4 0.32, forest 0.23 /255). Walk from
the meadow into the forest (8 m/s, 600 frames, every 5th saved): median Y' rises from the
start's adaptation to a plateau of 80 and falls smoothly to 67 (main 114 to 66), one turn,
largest 5-frame step 5.6 (main 8.4): no pumping.

## Leaf phase: transmission's cos term is tau / 3 (2026-11-28)

- **Bug:** `leafPhase` (gi.glsl, gi.cpp) had the cos term as `tau / pi cos b`. The
  area scattering phase of bi-Lambertian leaves with a spherical leaf-angle
  distribution (Shultis & Myneni 1988) is
  `Gamma(b) = omega / (3 pi) (sin b - b cos b) + (tau / 3) cos b`, with b the
  scattering angle (0 forward) and omega = rho + tau. We still divide by pi G with G = 1/2.
- **Derivation:** `Gamma ∝ mean over normals n of |mu'| |mu| (rho if mu mu' < 0, tau if
  mu mu' > 0)`, where mu' = n.in and mu = n.out. Straight back (out = -in), mu mu' < 0 for every
  n, so pure transmission scatters nothing back. Mirroring out swaps the two sides,
  so `Gamma_tau(b) = Gamma_rho(pi - b)`. Putting `Gamma_rho = rho / (3 pi) (sin b - b cos b)`
  into that gives the cos coefficient tau / 3. The cos term integrates to zero over the
  sphere, so the normalisation (integral rho + tau) holds either way. That is why the old
  test passed. The pure-rho half was already right ("backscatter 2 rho / 3 pi" in
  the voxel-look round 3 entry).
- **Effect:** with rho = tau, the sun single-scatter of foliage was 4.5% too dark looking
  toward the sun and 4.5% too bright looking away. Side views did not change. Pure transmission
  sent 0.0096 tau back. The term is used for the GI probes' foliage hits (`gi_probes.comp`) and the
  (1 - aligned) share of voxel crowns (`voxel_instance.frag`).
- **Measured** (Release, `Render 2560x1440, display 2560x1440`, DLSS, `--trees`, on main c5a8d2e;
  on 4f316ce with leaf light, with the contact change below, the start view is the same, 0.5943 against
  a floor of 0.5891): at the start view
  `1119 1355.9 -431 -1.55 -0.1`, main vs main mean |diff| is 0.5838/255 and main vs fix 0.5841/255.
  At the backlit edge `600 1205.6 -400 -1.55 0.02 --sun -0.9 0.4 0.15` the same pair is 0.5353 vs 0.5359.
  Linear luminance there: voxel pixels x0.9994, triangle pixels x1.0015. That is a correctness fix with no
  visible change at these views, so there is no flag for the old constant. `gi probes` 1.56 / 1.46 ms (main)
  against 1.56 / 1.48 ms, unchanged.
- **Tests:** pure-tau backscatter is 0, and `leafPhase` matches a 200k-normal Fibonacci
  quadrature of the integral above (2 / pi x the mean) for rho only, tau only and mixed leaves at six
  angles. Both fail on the old constant.
- Source: Shultis, J. K. and Myneni, R. B. (1988), "Radiative transfer in vegetation
  canopies with anisotropic scattering", JQSRT 39(2), 115-129. Found by an outside code read
  (2026-11-28) and verified by Monte Carlo.

## Haze profile against the aerial reference (2026-11-28)

Bounded 2026-12-02: the default stays clear, but `--look clearings` sets `--haze clean` (cli.md, `--look clearings`; "Meadow tint and the clearings grade as A/B (look lane, 2026-12-02)").

- **Problem:** beside the Chlorophyll aerial 1.jpg, our hill-shaded forest
  reads blue-grey where the reference's is near black (o4 shaded slope
  display median 50.9 under the working grade, 77.3 under main's, against
  33.5).
- **Premise checked first** (o4 / s1, one launch): the aerial perspective
  LUT's direct-sun term forced to x1 / x0.5 / x0 takes the o4 shade
  77 -> 66 -> 45 (default grade): the slab is single-scattered sunlight in
  the first 0.5-2 km of haze. Our shaded slope is 0.93 km away, the far
  ridge 2.1 km (heightfield ray cast), so 1.jpg's far / shade ratio of 4.0
  (its ridge is several km out) is guidance only.
- **Shadowed inscatter, measured and not kept:** current practice shadows
  the air per froxel with the shadow maps (Wronski 2014, Hillaire 2015
  froxel volumetric fog; Hillaire 2020's aerial perspective volume is
  unshadowed, and Unreal's Sky Atmosphere leaves shadowed air to its
  separate volumetric fog; epipolar sampling, Yusov 2013, for long shafts).
  Built as sun visibility per sample in our LUT's integral (terrain
  shadow-height map x cloud shadow, >= 1 sample / 50 m, the LUT read down
  to its first 31 m froxel instead of the 2 km one). It moves the shade
  only 3-5 display values (o4 50.9 -> 48.0, s1 64.3 -> 59.5) because the
  view ray crosses 1-1.5 km of sunlit air above the valley before the
  shadowed air at the slope, and it darkens the sunlit o4 far ridge
  (113.7 -> 95.7) whose ray crosses shadowed air. Recorded on branch
  `shadowed-haze` (adf4e22); backlog "Shadowed inscatter".
- **Chosen:** a `clear` preset: `summer`'s boundary layer
  (same floor, top, fade, scale height, background, g 0.7) with layer AOD
  0.01 instead of 0.03 (`Haze layer: ... AOD 0.01 + 0.01 above`). `summer` stays as it
  was (`--haze summer`). Clear is the default together with the
  2026-11-28 starting grade (entry "Starting grade from the tone match"):
  clear removes the summer in-scatter that had been standing in for the
  forest interior's missing ambient (the raster's ambient is 0.66 of the
  path tracer on the shaded floor, lane pt; the fix is lane spare-02's
  interior ambient), and with the new grade the walk's display level is
  kept (walk360 p50 28.9 on main under summer, 29.2 with clear and the
  grade). Scripts that omit `--haze`
  (motion-gates.sh, motion-clarity.sh, cloud-compare.sh, g1-evidence.sh)
  measure under clear from this change on: their summer baselines are not
  comparable. This sits below Ingold 2001's Swiss range (the
  "Haze as a boundary layer" entry chose its low end as a typical clean
  day): it is a look decision inside the physical model, the clear air
  after a front that the reference aerials show, not a new typical day.
- **Measured** on main's light1 forest (relief patch, `--trees`, 2560x1440
  DLAA; working grade wb7500 unless said; display Y' p50 and OKLCh of the
  p75 band; summer -> clear; floor: two clear runs of o4 equal to 0.1):
  o4 hill-shaded slope 49.9 -> 36.3 (1.jpg 33.5), C 0.028 -> 0.032, h 244
  -> 245 (1.jpg 0.030, 239); o4 sunlit slope 62.7 -> 49.6, hue 185 -> 181
  (1.jpg 151): its brightness was veil too (accepted: "nothing lit gets
  darker" is about surface light); o4 far ridge (2.1 km) 113.0 -> 90.3;
  s1 shade 65.8 -> 60.0; h2 mid forest 64.4 -> 54.8, hue 168 -> 151
  (5.jpg 135); sky p50 217.0 -> 219.6. Exposure meters 0.03-0.44 EV
  brighter (EV100 o4 12.48 -> 12.37, s1 10.71 -> 10.27). Cloud views
  move < 2/255 (wide 115.4 -> 115.3 mean, sunset 124.7 -> 124.8); at a
  10 degree sun o4 and the start view lose their haze glow (whole-frame
  mean 74.8 -> 65.5 and 81.3 -> 76.2), sky unchanged within 2/255. GPU
  passes unchanged (atmosphere 0.02 ms both, frame within noise).
- **Forest interior (walk360, `595.5 989.2 495.3 -0.785 0.0`):** whole
  frame Y' p5 / p50 / p95 8.1 / 27.0 / 56.0 -> 4.4 / 17.4 / 43.2 under
  main's grade (wb7500: 15.0 / 33.1 / 60.0 -> 10.4 / 24.1 / 48.2), EV100
  10.43 -> 10.41: the summer haze's in-scatter was lifting the interior,
  and the exposure's shade bound already holds there. Interior light is
  a separate remedy (backlog).
- **Rejected:** a stronger forward lobe (Mie g 0.7 -> 0.8): alone -2 on
  the o4 shade, with the AOD cut a further -0.8; the shade is 55 degrees
  off the sun, where HG phase changes little.
- **Remaining gap:** the s1 shade (0.5 km) is not haze: 59.9 at chroma
  0.053 with the haze's sun at zero. It is sky ambient on the shaded
  canopy (backlog "Aerial shadows lighter ...: the ambient remainder").

## Highlight chroma through AgX's shoulder (2026-11-28)

Bounded 2026-12-02: the default stays 0, but the clearings grade (`tools/grades/clearings-2026-12-02.json`, used by `--look clearings`) sets 0.6: see "Meadow tint and the clearings grade as A/B (look lane, 2026-12-02)".

- **Problem:** our clear sky displays pale (h2: display OKLab C 0.024 at
  L 0.86, 5.jpg 0.058 at 0.79). Stage by stage (pre-exposed HDR capture,
  grade off): the atmosphere is blue (rect chroma at a fixed Y: clean 0.117,
  clear 0.091, summer 0.076; ozone present), the clouds leave no veil (blue
  gaps between fair cumulus equal the clear-weather sky), the grade (G4)
  costs ~10 %, and AgX takes the rest: exposure meters the forest, the
  horizon sky lands in the shoulder, and AgX's inset and per-channel curve
  desaturate there (0.091 -> 0.024; 0.029 even 0.7 EV lower).
- **Practice:** AgX (Sobotka; Filament, Blender) desaturates highlights by
  design through its inset and per-channel curve, and offers "looks" (a
  saturation after the curve, "punchy" 1.4) for more; Khronos PBR Neutral
  keeps base colour, hue and saturation up to a threshold and only
  compresses above it; ACES 2.0's output transform tone-maps lightness only
  (Hellwig 2022 JMh) and handles colourfulness in a separate, hue-preserving
  chroma compression parameterized by the display's peak, then gamut-maps.
  Per-channel curves (AgX, ACES 1) skew and desaturate; max-RGB or
  lightness-only curves keep hue but need explicit highlight desaturation.
- **Where it belongs:** in the display rendering (as in ACES 2.0, chroma
  handling lives in the output transform, a function of the display's
  peak), not in the scene-referred look: the scene's colour is right. So
  the control is defined as "restore toward the graded colour's own
  saturation, by display lightness": for HDR the same rule applies with the
  weight's lightness range re-fit to the HDR curve's shoulder (backlog).
- **Built:** `Grade::highlightChroma` (0 = today's LUT exactly): after AgX,
  in OKLab, the display chroma is raised toward display L x the graded
  colour's C / L, weighted by smoothstep(0.55, 0.85) of display L, hue and
  L kept, bisected to stay inside the display gamut (a channel never goes
  further out than AgX put it), faded in over display chroma 0.004-0.008
  (below, a near-white's hue is mostly AgX's rounding; review F3: 0.002-0.004
  amplified that rounding on tinted whites) and capped at 4x, so the LUT is
  continuous. Debug checks the strength-0 bake at the old 2e-3, then the
  raised bake in the raise's own terms (renderer_frame.cpp
  `gradeLutRaiseCheck`: OKLab L kept, and outside the fade-in (a, b) within
  2.2e-3 x (2k - 1), k the chroma scale, since the raise scales AgX's
  rounding by k and k moves with the rounding of C). Neutral cumulus stay
  neutral (their scene chroma is low); nothing below L 0.55 moves (shade at
  0.25-0.35, lit crowns ~0.4-0.55); it can never exceed the scene's own
  saturation, so a sunset horizon is bounded by the sky's real colour. CPU
  estimate (grade.cpp, the h2 sky's measured HDR colour, G4): C 0.019 ->
  0.046 / 0.051 / 0.061 at 0.5 / 0.6 / 1.0; cloud white 0.001 -> 0.003;
  sunset horizon 0.049 -> 0.090.
- **Variant compared and rejected:** the same inside the curve (AgX's look
  saturation after the contrast polynomial, weighted by the curve's luma):
  matching the sky (0.058) takes 2.0 on the CPU and lifts the sunset horizon
  to 0.139 (not bounded by the scene).
- **Proof** (main ee101c1: clear haze, G4; 2560x1440 DLAA, 28 views, 0
  validation errors; base / restore 0.6 / in-curve 2.0; display OKLCh rect
  means): h2 horizon sky C 0.016 / 0.039 / 0.043 at L 0.877, hue 242 / 243 /
  241 (5.jpg 0.062 at 0.782, 253); cloud wide blue sky 0.042 / 0.061 /
  0.067, cumulus tops (L 0.89) 0.005 / 0.013 / 0.014, still white; cloud
  sunset sky 0.022 / 0.031 / 0.039, hue 72 / 72 / 75: the variant reads as
  a neon band at the horizon; 10 degree sun at o4 0.010 / 0.022 / 0.022.
  tools/tone-match.py: shaded forest, lit crowns and meadow at o4, s1, h2
  unchanged within 0.001-0.002 L / C (the o4 floor, two base runs, differs
  0.27/255 mean), score 19.89 / 19.81 / 19.81. The 1:1 horizon crop shows
  no banding (the 65^3 LUT is smooth through the shoulder). Higher sky
  angles (h2 up, L 0.60) barely move: the weight starts at 0.55.
- **Default off (0), the user's choice on 2026-11-28.** Proof at 0.6 on
  the final code (two launches, 0 validation errors): h2 horizon sky C
  0.016 -> 0.039 (5.jpg 0.062); cumulus tops 0.005 -> 0.014, white at 1:1
  with no speckle at the edges; sunset sky 0.022 -> 0.031 with its hue held
  (72); and the start view's sunlit white wall off-white -> cream, C 0.022
  -> 0.048 at L 0.884, hue 85: not invented colour but the scene's own warm
  tint (sunlight x cream albedo x the grade's 7000 K) that AgX's shoulder
  had whitened, the same mechanism as the sky. Asked with the wall crop,
  the user chose to merge the control off; its strength is chosen in a
  later look pass (backlog). At 0 the bake returns AgX's value unchanged
  (the early return), so main's picture is unchanged.

## Neural rendering as a look reference (director, 2026-12-02)

The user wanted DLSS neural rendering (NGX feature 18, "DLSS 5 NR") on our
own scene, as they use it in other games through OptiScaler. It is a tool
for judging lighting and tone on our camera and scene, never a shipping
path; the frame gates are unchanged.

- OptiScaler does not apply: it is a Windows DLL injected into a Windows
  process, and NVIDIA ships no Linux runtime for feature 18 (our pinned SDK
  310.9.16 lists it as `NVSDK_NGX_Feature_Reserved18`; the driver has only
  the `dlssd` builtin). A Windows build of the game under Proton was the
  director's first proposal; the user said to search first.
- **Choice:** DLSS5VKLayer 0.3.2-1 (github.com/bmitch87/DLSS5VKLayer,
  AGPL-3.0): an implicit Vulkan layer on the native binary hands each
  presented frame to a helper under Proton, which runs the model and hands
  it back. No engine change, nothing linked. Enabled per launch by
  `VKLayer_DLSS5=1`. Local install notes (the machine's, not the repo's):
  the helper needs the upstream issue #19 workaround under Proton-GE
  (DllCharacteristics 0x160 -> 0x100 on `dlssnr_helper.exe`), and the
  installer's global `VK_INSTANCE_LAYERS` pin was removed.
- Limits: the layer sees the finished frame only. Depth is absent and
  motion comes from `VK_NV_optical_flow`, not our vectors, so in motion it
  is weaker than a game that feeds the model its guides; it edits our
  panels too.
- Measured (RTX 4080, the user's start view with `--look clearings`,
  2560x1440, 1 pass): `eval=7.68 ms`, `flow_gpu=1.51 ms`; before against
  after 9.34/255 mean.
- The game's `N` panel (`game/src/nr_panel.cpp`, `--overlay nr`) changes
  the helper's settings at runtime through its `dlssnr-shmctl` tool: the
  in-game equivalent of OptiScaler's menu. Game side only; the engine
  gained `Key::N`.

## Textures shared by content across models (trees lane, 2026-12-03)

- **Found:** the Megascans tree variants each ship their own copy of their
  species' bark, twig and leaf maps; loadGltf's texture cache was per
  model, so every variant uploaded them again. light1-energy1 loads 264
  KTX2 files with 57 distinct contents (1984 MiB on disk, 358 MiB unique);
  energy2a (bark at 4096) 264 files, 54 distinct (4374 MiB, 931 MiB unique).
- **Choice:** `Renderer::uploadTexture(contentKey, load)` keeps a texture
  under a caller's content key and returns it when the key comes again;
  loadGltf keys each image by an FNV-1a-style hash over 8-byte words of
  its KTX2 bytes (and their size) and the colour space. Textures are never freed one by one, so sharing is safe. Generic:
  any glTFs holding the same image share it.
- **Measured** (start preset with `--trees --visibility on --look clearings
  --voxel-self-shadow 0 --voxel-shadow-offset on --cascade-ladder on
  --grass-trunk on --grass-banks on --shadow-scroll on --gi-fresh-budget
  1024 --freeze-time --game-time 600 --tree-palette light1`, 2560x1440,
  `Loaded: resident`): 7924 MiB without sharing (main's binary, 08:27)
  -> 6644 MiB with it (08:07); energy2c with its 4096 bark 6888 MiB.

## Exposure snaps to its target after a cut (canopy lane, 2026-12-03)

- Problem: `Renderer::cut()` (every `--capture-views` view) put the exposure
  back to `kInitialEv100` (15), and the meter eased from there at 1.5/s. A
  45-frame view covered 68 % of the way: at the clearings forest pose
  (`-292.4 1232.8 401.6 2.356 0.2`, morning configuration) it printed EV100
  11.39 where the game settles at 9.80, 1.6 EV dark (display mean 25/255
  against 46/255); the default 120 frames left ~0.26 EV. Lanes judged the
  forest interior and the key on these frames since 2026-12-02.
- Choice: for the first 30 frames after a cut (and at launch) the adaptation
  step is long enough to land on the target each frame (`kExposureSnapSeconds`),
  as engines do on a camera cut (Unreal: PostProcessEyeAdaptation.cpp sets
  ForceTarget on `View.bCameraCut`). 30 frames because the GI probes and ground cache start cleared
  and warm up over the first frames; the meter follows the image while they do.
  Interactive adaptation is unchanged except at launch.
- Measured (report 2026-12-03-day-canopy.md): forest 30 frames EV100 9.77, 180
  frames 9.77; start view 12.71 / 12.70; placement off, two launches with the
  same list: every view `diff 0.0000`, the first view included.

## Exposure for the shade: `--effects exposure-shade=N` (canopy lane, 2026-12-03)

- **Problem:** at the clearings forest pose the plain meter wants EV 7.41 and the exposure settles at 9.80: the highlight rule (95th percentile of the frame held under white; sky gaps and sunflecks cover ~11 % of the interior at the plain meter's exposure) binds, with the shade cap (3 EV over open light) 0.2 EV below it. The interior reads 2.4 EV darker than the meter would give it. Open views are unaffected (the meter binds, the bounds do nothing).
- **Chosen:** `exposure-shade=N` (default 0 = off, bit-identical path: `exposure.comp` reads the 95th percentile and the cap 3 EV exactly as before). N > 0: the highlight rule pins the 85th percentile (15 % of the frame may clip) and the shade cap is 3 + N EV. `PostConstants` grows 40 -> 48 bytes (push constant, static_asserts updated; `SceneData` untouched).
- **Measured** (clearings forest pose `-292.4 1232.8 401.6 2.356 0.2`, morning configuration, energy2c, frozen 600, 60 frames, Render 2560x1440, 0 validation errors; day-canopy report section 4): off EV 9.77 / display mean 48.7 / p5 6.6; N = 1 8.54 / 74.1 / 15.2; N = 1.5 8.04 / 87.0 / 21.4; N = 2 7.54 / 101.4 / 29.8. Contrast (std) 63-68 throughout. Start view: off and N = 2 identical (EV 12.71, mean 97.5). N is the director's pick from `es-sheet.jpg`; whether the darkest 5 % stays near black is a look call, not a number.
- **Pumping** (one view walking from the meadow into the forest, 1200 frames at 1/60 s, `--camera -318.4 1223.5 416.6 4.189 0 --camera-velocity -3.47 -1.59 2.0`, a frame every 10; off against N = 1.5): the per-frame log2 ratio of the linear frame means (N / off) is 0.00 in the open, rises to 0.46 at most in the forest and returns to 0.01 at the end; it never goes below -0.00, so N does not expose darker than off anywhere. Its largest step between two saved frames is 0.08 EV (10 frames), against 0.25 EV that the adaptation rate (1.5 EV/s) allows over the same time: no overshoot, no extra pumping. The ratio is a proxy for the exposure difference (tone mapping and content move it too); the game prints only the final EV (10.96 for both).
- **Not done:** the walk back (forest to meadow) was not run; local exposure (Unreal 5 local exposure, bilateral grid) stays the alternative if a lifted global exposure greys the interior.

## Dark bars under the clouds at the horizon (2026-12-24)

User report: dark, blocky streaks where the clouds meet the horizon, seen from about 2,300 m toward a low sun; "fixed once already". It looks like the blue fringes of 2026-11-20 and the contour lines of 2026-12-03, but the cause is another.

- **Cause:** `clouds_resolve.comp` read the remembered cloud distance with `textureGather` at the pixel's own center, where the sampler rounds to one side and `fract()` to the other. In a view that stands still each frame took the distance of the next texel, so the far distance of the clear air below crept up into the cloud, column by column, and never left (worse after 400 frames than after 50). In the code since 2026-11-19 (`6b002721`), harmless until `cloud_rays.comp` (2026-12-22, `d990bc52`) took haze light away by that distance: a cloud 75 km off lost the light of far more air than lies before it.
- **Choice:** the four texels are asked for at the corner they share. The distance is also held to what the rays around it see, as the color is, and distances are averaged by the haze before them (`kHazeReach`, 20 km): half near and half far cloud got the shadow of the distance halfway, which left a dark comb in a view that turns.
- **Ripples in the beams** in a view that turns: the rows of the gradient noise in `cloud_rays.comp`. With Ray Reconstruction it now takes noise without a pattern. Four times the steps cured it too, at a cost.
- **Not the cause:** the settings `play-valley.sh` left out (the bars are there with and without them). They are the defaults of `--place` now all the same.
- **The land's edge:** tiles that reach over the edge of the height data end there (`TileNet::endAt`); before, a smooth strip stood beyond it. Only tiles at the edge changed; elsewhere a few hundred pixels on the seams between tiles take the other of two equal surfaces.

## A grid in the clouds after every stop (2026-12-24)

Small patches of dots in rows in the high clouds, in the same user screenshot. Only in real time, in the second after the camera stops, so captures of a view that stands or moves evenly never showed them.

- **Cause:** blocks that rest hold what lay there when they were last marched. `clouds_resolve.comp` took them for as good as new as soon as a frame didn't move, so after a stop they held the history to the clouds of another view, block by block, until each had its turn (the high clouds': two looks a second).
- **Choice:** the processor counts how many of the last frames together moved the view less than half a pixel (`CloudConstants::stillFor`; a slow drift adds up too), and a block marched before those counts as little as in a view that moves.
- **Tried, reverted:** letting each look count for the pixels around it as well; the dots got stronger.
- **Measured** (flight, turn, stop at the game's own speed, 118 fps, dots repeating every block pair against other spacings): 1.13 against 0.54 before, 0.42 against 0.35 now; 10 of 71 frames with dots before, none of 68 now.

## One renderer (2026-12-24)

The owner, on a project that felt messy: "Just get rid of old stale and unnecessary content so we have a clean project."

- **Choice:** the first renderer (raster passes, cluster and voxel detail levels, shadow cascades, light probes, forests placed
  by rules) is out, with its test world, flags, tools, tests and documents. Every change had to work around it, nobody played with
  it, and the trial of 24 December showed that path traced trees need none of its detail levels (open forest 0.6 ms, closed
  1.8 ms).
- **Proof:** the traced scene of five views is the same to the last bit: 298,947 records, and depth, normal and colour of every
  pixel. 190 MiB less memory before the land. Mesh shaders, fragment interlock and min-reduction sampling are no longer asked of
  the graphics card.
- **Gone with it, to be made anew when trees come:** plants that bend branch by branch (3 ms for 19 trees).
- **Assets** (owner, the same day: "delete all teh assets and keep only the currently used ones we will get new ones"): 91 GB of
  files down to 1.4. What is used was not guessed: every file the game and the editor opened was recorded over all six weathers,
  day and night; without the rest the scene is the same to the bit. Not in git, so they can't be brought back.
- **Size:** 44,100 lines less in code and tests, some 20,000 in documents. All of it: tag `before-cleanup-2026-12-24`.

## Black dashes in tiles on shaded slopes: the land has an underside (2026-12-24)

- **Seen by the owner** in flight: rectangles full of black dashes on slopes in the shade, changing with the camera's height.
- **Cause:** the eye's rays meet the land in four choices of tiles, bounced light only in the coarsest. Where that one lies
  higher, light started under it and found darkness. In the sun it hardly shows.
- **Choice:** bounced light passes through the land's triangles from below (`landSides()` in `ray_hit.glsl`); only the land is
  one-sided, all else is met from both sides. No cost: 10.09 ms on the meadow route against 10.01 and 10.11.
- **Tried:** light that starts twice as far out: no change. Bounced light in the eye's own choice of tiles: cures it, but such
  rays also meet the plants of that choice, which were left out of bounced light to save time.

## Patches of meadow that glow for a moment: a cap on what the light memory takes in (2026-12-24)

- **Seen by the owner** in fast flight: soft yellow patches that come and go in different places.
- **Cause:** a cell of the light memory counts from 4 samples on, and a sample could be 12 times as bright as a white surface
  in the sun. One glint in a new cell lit all around it. Not there with the memory off.
- **Choice:** no sample above what a white surface sends (`mostRadiance()`), more at a low sun, as the light is counted on level
  ground. The picture's mean moves by 0.1 of 255.
- **Also:** the memory's first ray fell through tiles that only some kinds of rays see. It meets the same land as the rest now.
- **Wrong first guess:** gaps in the clouds' shade. Pictures after a jump in time mislead: the memory starts empty there.

## A camera adds depth (2026-12-24)

- **The owner:** everything in Meridian looks duller than it should, path tracing or not; not to be patched in single things.
- **Cause:** half of it the scene, which had no dark things (with trees spot A spans 7 stops of light and dark, without 3.3; photographs
  5.4 to 7.7), half of it the camera: `Grade::straight` passes light on in a straight line below 0.65 of white. It came in for the
  clouds, which AgX had squashed into one white.
- **Choice:** `Grade::depth` 0.35: below the middle the picture falls off faster, easing in under 2 stops over grey and letting go
  of the last darks. By brightness, so colours don't grow stronger (a contrast for each channel turned the sky turquoise). The
  exposure rises by 0.15 to keep the middle.
- **Measured**, before and after, from dark to bright on the land: spot A with trees 7.0 and 8.5 stops, evening 4.8 and 6.3, dull
  sky 2.1 and 2.8, under clouds 3.7 and 4.7. Contrast within the clouds 0.043 and 0.045. It is baked into the table of the grade: no cost.
- **Tried:** 0.7: trees become black holes, dusk too dark.
- **Before it:** `--grade tools/grades/without-depth-2026-12-24.json`. **Waiting for the owner's eye.**

## The land's colours are measured (2026-12-24)

- **The owner:** everything is duller than real life; asked for research on real colours, then "make it properly".
- **Cause:** one rock and one pale pink for the whole valley, set by judgement. The real one has red beds over grey and tan ones.
- **Sources,** of the very place: Sentinel-2 surface reflectance (Copernicus; 8 September 2023 and 4 July 2024, no clouds) for how light and what colour each
  kind of ground is; Bryant 1979 (USGS Professional Paper 1073) for the beds, some 300 of them with colour chips and thickness; USDA NAIP photos for what
  lies where. Aerial photos and chips alone mislead: the first are stretched towards orange, the second show clean stone and come out pink.
- **Choice:** `RockRecipe::formations`: rocks above each other, each with its beds' colours by share. In the valley red begins at 1600 m across the beds, with 60 m
  of both in turns. A bed is half its chip, half the dust that makes the whole the satellite's (a seventh lighter, for the shade between stones).
  Rubble carries the colour of its rock downhill (`GroundCover::fallen()`, 16 million texels, 61 MiB).
- **Measured,** Meridian's light from above against the satellite at spot A: grey rubble red/green 1.29 (1.25 to 1.32), blue/green 0.78 (0.76 to 0.78); red ground
  1.73 (1.86 to 1.90) and 0.74 (0.67), haze and all; the meadow 0.45 times as light as the rubble (about 0.43). No cost: 11.64 against 11.55 ms.
- **Judgement, not measured:** the shares of the lower beds, which the report names without thickness.
- **Tried:** chips as they are (too light and pink); the aerial photo's proportions (orange as a desert); chips times one factor (mint green beds).
- **The owner:** more real than before, "but we might need to revisit this again": once the forest stands.

## An eye that gets used to the light's colour (2026-12-24)

- **Fault:** in the evening's shade everything was milky and purple: only the blue sky lights it, and white was fixed at 6504 K.
- **Built:** the metering pass divides what is seen by the surfaces' own colour (Ray Reconstruction's guide) and so has the light alone, near things
  counting most (`histogram.comp`); the exposure pass gets used to it at half the pace of the brightness (`adaptWhite`, exposure.comp); the last pass
  shifts the three kinds of cones (von Kries in CAT16). A camera has to guess the light from the picture and takes red rock for a red light.
- **Degree:** half for light bluer than day's, a fifth for warmer: shade stays a little cool and an evening golden. At 0.8 haze and sky turned yellow.
  White is the light on the ground at midday (red 1.01, blue 1.07 against green), so days look as before. By night it fades out.
- **Measured** at spot A: 1.00 and 1.12 at 8:00, 1.01 and 1.09 at 10:00, 1.02 and 1.06 at 12:00, 0.78 and 1.65 at 18:18, 0.83 and 1.47 at 19:18.
- Without Ray Reconstruction there is no such guide, and white stays fixed.
- `exposure.white-cool`, `exposure.white-warm`; what it finds is printed at the end of a capture.

## An eye instead of a camera (2026-12-24)

- **The owner:** real life is the model, not other games; the engine first, the game second; "lets go with the new approach", judged on a phone, so
  not for good yet.
- **Why the picture was dull:** colours look about 1.5 times as strong in noon light as on a screen of 200 cd/m2 (Hunt effect, by CAM16). A picture with every
  colour right must look dull there. And the exposure averaged the picture, so what things are coloured moved it.
- **Built:** `docs/designs/eye.md`. `Eye` knows the scene and no screen, `Screen` the other way round; Meridian's look is empty.
- **Undone by it:** `Grade::depth` (by day a screen needs the scene's own contrast, no more) and the turn of blues by -10 degrees (a fault: the sky was
  turquoise). Both were this renderer's own and approved by eye.
- **Tried:** bright regions kept in full: clouds at their best, but the sky burnt out from the shade. Kept to a third from 1.6 stops on, as with the camera: clouds flat. Now a fifth
  from 2.6 stops on: only what doesn't fit on the screen gives way.

## Clouds over the peaks, and green as far as it really goes (2026-12-24)

- **The owner** on the valley at 14:00: "the distance looks so absolutely bland and worse".
- **Clouds:** they always cast shadows, but the weather spreads them unevenly over 60 km, and the valley lay in a gap, the same one each time. Observed over the Rockies:
  heaped clouds form first over the highest ground, most of them in the early afternoon. So high land in the sun draws them (`CloudCover::Drawn`, `sky.cloud-peaks`): by day, low heaped
  clouds only, and never a gap there. Some of these views cost 0.5 to 1.5 ms more, for there are more clouds in them.
- **Green:** 81 % of our land was bare; by satellite (Sentinel-2, 8 September 2023) 26 % is, 25 % thinly grown, 49 % green. The limits of meadow and plants are now
  set by that: thinning out up to steep slopes and to 3900 m instead of ending. Now 36, 16 and 48 %; under 3650 m nearly everywhere within 10 points. That ribs are greener
  than gullies came by itself, from the rubble that runs there. Slopes over 40 degrees are still too bare (72 % against 13).
- **Not done, on purpose:** structure for slopes of rubble. In aerial photos of 0.3 m real rubble is as smooth as ours; what makes slopes rich is what grows there.
- **Not cured by it:** distant land still spans 2.3 to 2.6 stops from dark to bright (photographs 4.3 to 6.3). Green is one colour of grass until the forest is there.

## The forest stands where the real one does (2026-12-24)

- **The owner:** "Yes go ahead with the forest", then "i just want to make sure that this time and from now on we follow proper game dev, engine architecture". So: measured first, a design
  with pass marks (`designs/forest.md`), its own library without Vulkan, species and places as text, tests, and what only moves code committed apart.
- **Real trees, not a scatter.** The land is a real valley, and it was surveyed by laser from the air in 2020 (public domain). 73,223 trees over 2 m were found in 3 km², each with its
  height, crown and whether it carries needles; the first trial with them was the largest gain of the picture so far. But the owner, the same evening: "the goal is not
  an absolute replica of the place". So the survey stays as teacher and yardstick, and the rule that grows a forest anywhere comes next.
- **Records, not a rule on the GPU.** Stones and small plants are worked out where they are looked at; trees are decided once, on the processor, by cells of 256 m, with a key for ever. The
  renderer, the physics and the wind are to read the same ones.
- **No second way into the picture.** Trees go through the tables, levels and records that stones and plants had. Their level is chosen by the error it makes, in pixels.
- **NVIDIA's `ommlod`** (Apache 2.0) is the candidate for the far levels, not taken yet: it builds here unchanged and makes our branches a hundredth as heavy at 50 m, but nobody has
  judged how that looks. Their partitioned scene list waits until the plain one passes 1 ms.
- **Put right:** the trial spruces were never too dark. The number that said so had measured the shadows between them.

## Mountain air, and why the distance is dull (2026-12-24)

- **The owner:** "the aerial view and the distance still reads sadly way to dull ... distance is the point where realism dies harder". Measured this time from above, on the same 1.8 x 1 km
  as the satellite (Sentinel-2) and the aerial photo, by the size of what changes (`meridian-research/trials/distance/`).
- **A fault: the wrong air.** The valley's heights begin 1,954.6 m above the sea, and the engine took their zero for the sea. So a valley at 3,000 m had the air of 1,000 m: haze dimmed
  29 millionths a metre at 550 nm. At Storm Peak in Colorado, 3,220 m, the median of 2011 to 2024 is 13 in summer and 6 in autumn (Atmos. Chem. Phys. 26, 6593, table 1). It came from
  placing the new land at the old one's height "so that haze and clouds sit as they did".
- **Now** a place says how high it lies (`Place::aboveSea`) and its air follows (`Atmosphere::raised()`): 8, and one sees 228 km far instead of 96. Clouds stay where they were.
- **What it brought:** from above light and dark span 2.2 stops instead of 1.9 (satellite 2.7). Detail of 10 to 40 m is now as strong as in reality.
- **What is still missing, by trying each cause on the measured picture:** large patterns (over 320 m: 0.16, real 0.37) and red against green (3.4, real 7.9). Putting dark woods of broad
  leaves into the picture alone brings 0.32 and 6.0. They send back 0.035 of the light, bare rock 0.10 to 0.16, and real meadow without trees is only 5 % of that land. Ours is one khaki
  meadow of 0.09 that hardly changes (0.25 stops). So: broadleaved woods by the forest's rule first, then meadow from lush and dark to dry and light.
- **Not to be hidden** with contrast in the eye, as before.

## Plants compete for the ground (2026-12-24)

- **The owner**, on the valley from afar: "this doesn't look photorealistic AT ALL"; on the plan: "once again should be a engine capability and not a hard coded tweak for the game".
- **Found by laying ours over the real land:** open ground was three to four times too even at 2 to 32 m. A plant asked only whether its causes were met; nothing competed, and the side to the
  sun was no cause at all.
- **Now** (`designs/plant-cover.md`): moisture and exposure from the land's shape, the sun of the place's latitude and its treeline; communities compete on them, with patches as wide as measured;
  one cooked map says who won, and near, far, processor and graphics card read it. Surfaces and plants name the covers they belong to. The engine knows none of them.
- **Tested on land it wasn't tuned on.** Not a copy: nothing of the real valley's plants is in it.
- **Altitude limits of single plants are gone** where a plant belongs to a cover: cold is the cover's business.
- **Turned down:** painting real aerial photos on the land (a copy, wrong up close, and nothing for another place); more noise on the colours (patches must be other plants, by causes).

## The forest grows by itself (2026-12-24)

- **The owner:** "the forest should grow by itself", an engine capability and not a tweak for this valley; avalanches left out for now.
- **Now** (`designs/forest-rule.md`): the land's causes, each with a name; species that compete for every 4 m, open ground among them; trees out of that map, the larger first. All that is particular to a
  species is its text file, with heights counted from the place's treeline, so it is at home on any mountain. 826,000 trees on 64 km2 in half a second, 3 s the first time.
- **The numbers are learned, not chosen:** `tools/tree-survey/teach.py` from surveyed squares, `compare.py` holds what grew against what stands there. Four forests of one rule are judged, or luck
  passes for a fault. The third square stays unopened until the marks are met.
- **What made it look like a forest** was not the numbers of trees, which were right early: that stands close or stay open, that a lone seedling in grass dies, that young ones huddle.
- **Tried:** single crowns' grain taken out of the patches (woods too open); how firmly stands close, from 2.5 to 9 (no matter: the lesson adapts).
- **Trap:** a survey's tallest "trees" are the edges of cliffs. Taken as they were, they grew trees of 60 m.
- **Not the list of things but their weight costs:** see "The far forest" there.

## Far trees had become fat (2026-12-24)

- **Found by measuring a level against the finest tree** from twelve sides: the far ones covered 1.15 and 1.51 times as much and sent back a fifth less light. Leaving needles out and making the rest wider
  keeps their area, not what they cover: in a crown needles hide one another.
- **Now** `tools/trees/far-levels.py`, for any tree: clumps that cover as much as the tree, each level with its own material for its light. Seven levels, down to 40 triangles.
- **Small trees change level in one step** (`putThing(apart)`): 177,000 things in the wide turn became 134,000.
- **Measured** on the forest route: 90 fps and 64 (slowest 1 %) before, 92 and 71 now, 99 and 80 without trees.

## Clouds came out from behind things as a chessboard (2026-12-24)

- **Seen** in the film of the forest route's turn: a cloud beside a mountain in blocks for some ten frames, and dots in the clouds behind every tree that had just passed. Old, but with a forest it is everywhere.
- **Cause:** clouds are looked at block by block, each in its turn. A block last looked at while a surface hid the sky holds "no cloud", and was used as sky as soon as the surface had moved on.
- **Choice:** a block with a pixel that was hidden last frame and shows sky now has its turn at once (`uncovered()` in `clouds_plan.comp`, as the high clouds already had it); and what was looked at against a
  surface no longer counts as sky (`clouds_resolve.comp`). No cost: 92 fps and 71 before and after.

## Trees read against the ground, and hold up right before the eye (2026-12-25)

- **The owner:** "make sure every lighter tree reads properly", "the green from the ground and the trees are very similar specifically at a distance", and of a close-up "the leaves look really bad and the
  bark looks texturless is that intended??" All three were faults.
- **Pale far trees:** found by drawing the whole valley with full trees (which costs only 0.7 ms more there). The tool that makes the lighter ones missed the shadows needles throw on one another.
- **The ground too green:** rock and rubble have the colours of a satellite picture of 8 September, the meadows had those of my eye: 15 % too green, too dark, too saturated. Now the same day's.
- **Blades for needles:** the finest level holds a ninth of them. The full tree of the study is in now, as parts, for the few trees within reach (`forest-rule.md`, "Right before the eye"); boughs wear the trunk's scanned bark.
- **Trap: ghosts.** What decides on the processor and on the graphics card which trees are near must agree to the last one, in number and in size: one that only the shader takes for near is missing for some rays.

## The forest at 90 fps inside too (2026-12-25)

- **Measured first, twice.** The design said the list of things was the cost; it was a third of it. One run with settings switched by `--run-at` gives each part's price from a single start.
- **What the land hides is left out** (`land_horizon.comp`): 68 to 93 % of the trees in view. Any vendor, no memory. Nothing visible is missing in ten views, night and low sun among them.
- **Trees are asked by patches of 64 first** (`land_tree_patches.comp`), on the graphics card: half a million questions a frame became some ten thousand.
- **Bounced light meets the second level** of near trees, 668,000 triangles instead of 2.9 million.
- **Tried:** bounced light on still lighter levels: as fast, but light leaks through them from within, and under the trees it was up to twice too light.

## No two spruces alike, and dead ones among them (2026-12-25)

- **Now** 21 shapes of one species: three ages in the open, three in company, some of each; at the treeline; with two tops; broken; dead with their twigs, long dead, stubs. Which one stands where follows
  from its height, how closed the wood is around it, how near the treeline, and whether it lives (`TreeShape`). 3 of 100 stand dead in the open, 8 in the most closed wood.
- **One species, one set of real branches** (`tools/trees/branches.py`): 15 living, 6 dead, set some thousand times in each tree. The tree itself is a list of matrices (`X.tree`, `geometry/tree_model.h`),
  so 21 shapes take what one took before.
- **Real needles out to 14 m** instead of 5.5: they are shared meshes and cost 0.4 ms more, and nothing that stands for them came close by the eye. Further off branches are small pictures of
  themselves, needles as strokes with the chance that they cover a place: one border around the best covered made a leaf of every twig.
- **Limits by work, not by number:** near trees share three quarters of the records there is room for; if they are too many, all of them alike are whole only from nearer on.
- **Measured** on the walk through the dense forest: 88 fps and 74 (slowest 1 %), 90 and 77 before; trees cost 1.6 ms there, the owner's limit is 1.3. Not met yet.
- **Thousands of small meshes load together** (`uploadMeshes()`, `buildBlases()`): one by one, each was waited for four times, and the start took some 35 seconds instead of 20.
- **The owner, walking:** seams around the trunks, branches with stretched bark, dead ones that didn't look natural, needles without texture. The causes:
  - every length of trunk was taken for a stone and had the soil of its own foot on it (`ray_hit.glsl`);
  - a scanned bark isn't closed around: the tiles are, now, cut where the two sides differ least (`tools/trees/pictures.py`), and lie as large as the tree is thick;
  - dead boughs were six-sided tubes cut off blunt. After photographs: thin to the end, with yearly knots and kinks and side twigs, splinters where they broke; the wood grey and split, not bark painted white;
  - needles narrowed from the middle on, like grass, and their pale bands were a texel wide.
- **Asked: supersampling?** Rays at full resolution (DLAA) take 19.9 ms instead of 10.8 and look the same on the ground. What is grainy there is what lies there, not how it is sampled: where a ray hits the grass its blades are 2.0 to 2.4 mm wide
  (median), a rendered pixel is 3.3 mm wide at 2 m and 8.4 mm at 5 m. The grass goes, for one with broad blades.
- **Trap:** a mistake that made the boughs into barrels also made every measured mark better. Marks don't replace looking.

## The ground knows the trees, and meadows are closed (2026-12-25)

- **The owner:** the ground "is not as detailed as i would want", "i want to swapp our current "grass" assets because they are quite noisy". Six new scans and plants, chosen together (Quixel).
- **What lives under trees is one more plant community** (at first `PlantCover::crowns`; soon replaced: "Trees are causes, not discs", below): the forest tells the land once, when it has grown (`Land::growUnder()`), and at first a place said
  which community lives under which tree. Layers and plants answer to it as to any other, so grass gives way there by itself, near and far, with nothing new on the graphics card.
- **Under spruces** now: brown needles and twigs (two scans), few stones (`buried`: litter hides them), low berry shrubs, and fallen twigs, boughs and logs made of the spruce's own wood (`tools/trees/fallen.py`).
- **Plants for every distance** (`tools/plants/make-plant.py`): each level has fewer and broader blades, laid along the real ones, that cover as much (within 1 to 4 %) and shine as much. The engine takes a level
  once a pixel is as wide as its blades (`blades`). The old grasses were drawn blade by blade out to a hundred metres.
- **Meadows are closed now**, three times as much leaf as before, at the same cost: 10.2 ms in the meadow.
- **Colours** as they were matched to the satellite's picture of 8 September: compared from the air in three views before and after, then the tints taken down by the difference.

## Grass that trembled, taken for noise (2026-12-25)

- **The owner** finds the ground noisy. After the swap the new grass measured worse near the feet than the old: 1.70 of 255 a frame step against 0.97, standing still.
- **It wasn't noise.** Six settings against noise (light of the whole tuft sooner, broader blades sooner, one bounce) changed nothing. A map of where it flickers showed whole blades, several pixels wide; with the
  plants held still 0.67 was left (the old grass: 0.53). Each tuft shivered 2 to 5 times a second by a fixed share of its lean, in the faintest air, and on a sunny slope there is always some.
- **Now** a tuft trembles only in what rushes through it (from 1 m/s, fully at 6, down where it stands); below that it leans and rises as the gusts go: 0.70 in calm air, and 0.78 instead of 1.75 in a wind of 4 m/s.
- **Rule:** before anything is done against noise, the same picture with everything held still (`wind.plants=off`), and a map of where it changes.
- **The denoiser's preset E** halves what is left at middle distance (0.79 to 0.34) for 6 % of its detail; nearer 1.66 to 1.32, measured before the change above. Not taken in the end: "Calm while moving", below.

## Trees are causes, not discs (2026-12-25)

- **The owner:** the ground under the trees "is a bit to uniform and round it should and must feel natural"; "Dont get attached to the colours", "i want our engine to be dynamic and super flexible".
- **Now** a tree says how much it shades and sheds, and nothing about what lives under it. Four communities (needles, whortleberry, moss, thin grass) compete there with all others, on shade, litter and moisture
  (`docs/designs/plant-cover.md`, "Under trees"). `PlantCover::crowns` and `PlaceTree::under`, some hours old, are gone again.
- **On colours:** they are data of a place, matched to one day's satellite picture, and no goal. Seasons and dryness are to change them from causes; nothing may be built that needs them to stay.

## Calm while moving (2026-12-25)

- **The owner** wants the picture "crispier", finds it hard to say what that is, and left the choice to me: "if you think it helps go for it".
- **What it was:** what moves was *sharpened* (`path-tracing.motion-sharpness` 0.5). Things a pixel wide flicker as they move over the pixels, in the exact picture too, and sharpening made that stronger.
- **Now** what moves is softened (the setting at -0.6; `softened()` in tonemap.frag): each neighbour gives up to a thirteenth. By how fast it goes over the screen, from 45 to 270 pixels a second, so grass that sways slowly and all that rests
  is as sharp as before, at any frame rate. After a stop the sharpness comes back over a quarter of a second (`cameraMoves`), not in one frame. Measured on the research session's bench against exact pictures, at 90 degrees:

| | Pixels that flicker: meadow turning, walking | Forest turning, walking | Real detail walking in the forest, 1, 2, 4, 8 pixels wide |
|---|---|---|---|
| sharpened by 0.5, before | 0.8, 6.4 % | 3.2, 8.3 % | 42, 78, 88, 92 % |
| the denoiser's preset E | 0.5, 3.4 | 1.4, 4.9 | 28, 60, 73, 81 |
| softened by 0.35 pixels, by movement a frame | 0.3, 4.5 | 1.8, 6.4 | 34, 70, 85, 92 |
| softened by 0.45 pixels, by movement a frame | 0.1, 3.5 | 1.0, 5.4 | 29, 65, 83, 91 |
| **strength 0.6, by speed a second** | **0.1, 3.5** | **1.0, 5.8** | **32, 67, 84, 91** |
| strength 1 (the quadratic B-spline), the same | 0.1, 2.8 | 0.6, 5.3 | 29, 65, 83, 91 |
| softened by 0.55 pixels, by movement a frame | 0.1, 2.6 | 0.5, 4.6 | 24, 59, 81, 90 |

- The speed limits, the weights instead of a width and the warning about the stop are the research session's. **Not seen in motion yet:** the second after a stop; it is built, no film of it was looked at.
- So preset E isn't taken: as calm, but it loses more of what is 4 and 8 pixels wide, and slow movement with it.

## Shrubs instead of moss, grass in small tufts (2026-12-25)

- **Two faults seen in an evening picture:** moss under trees was a flat carpet; grass at the edge of a patch stood in rows with pale feet.
- **The moss** was a scan of short turf: 7 mm of relief over two metres (the needles' scans have 18 and 32). A layer of the ground can grow in *cushions* now (`GroundLayer::cushions`: how wide, how high): domes side by side, each of
  its own size, what lies beneath showing between them. Any flat scan can be moss, bog or tussocks so. The same on the processor and on the graphics card. Ten layers a place instead of eight.
- **Then the owner:** "Do you think moss is the appropriate texture in this environment?" No. The survey of this very forest has low whortleberry on 37 % of its spruce woods' ground on average, and moss on a few per cent; ours had it the
  other way round. Whortleberry leads now, as mats of small bushes; moss is left where it is wet and dark (`designs/plant-cover.md`, "Under trees"). The cushions stay, for places that have it.
- **Soil on posts:** each scan lay on its own low points, so coarse soil stood three centimetres over turf, and a clod among grass was a little red pillar. Layers meet on one level now, that of all of them by their shares.
- **`land.check` works again:** it compared with land that had no trees, since the ground knows them.
- **The grass** scans are round pieces of turf, 0.6 m wide, set one centimetre deep: from the side their rim is a planted row. `make-plant.py` gives them an uneven rim (`outline`) and cuts small tufts out of them (`only`); they stand
  deeper. Under trees it is nearly all small tufts now, in meadows they loosen the edges.

## Far grass was pale in the shade: triangles wound against their normals (2026-12-25)

- **The owner:** "the issue on the far grass needs fixing no doubt". In evening shade the meadow turned pale and mint from some 20 m on, in one line; at noon it was there too, weaker.
- **Measured** against grass at its finest everywhere that also shades itself everywhere (two shader changes, linear light): behind the line 2.0 times too light at 18:00, 1.3 times at 13:00. What was too much was
  nearly white: the sky, mirrored.
- **Cause:** every simplified level of the grasses and berry shrubs (`make-plant.py`), and the needles of the living spruce branches (`branches.py`), had triangles wound the wrong way round. The rays take the side they
  come from by the winding, so the normal pointed away from the eye and was turned until it just faced it: every blade was lit as if seen from its edge, where all things mirror.
- **Now** a model's triangles are turned to agree with their normals when it is loaded (`windAsNormals()`), whoever made it; both tools are mended too. Behind the line 1.2 times at 18:00, 1.06 at 13:00. The spruces near the
  eye lost a grey-green veil with it.
- **The rest:** bounced light meets no plants beyond 14 m, so nothing hid the sky from them. The tuft's own leaf does now, by the density the sun's light already goes through (`throughTuft()`): 1.1 times at 18:00, 1.00 at
  13:00. Free: 86 fps on foot in the meadow with it and without, two runs each. What neighbours hide of the sky is still missing.
- **Turned down:** the light of the whole tuft instead of a blade's (`land.leaf-pixels`) was suspected twice: off, nothing changes in the shade.
- **Trap:** the tools judge a level by diffuse light alone, whichever way a leaf looks. That can't find a wrong normal, nor too much shine.

## Another grass (2026-12-25)

- **The owner:** remove the Quixel grass entirely and use Poly Haven's. Of the first try, a fescue grown and painted by us: "a bit to perfect and thin", "round bloobs" at mid distance, "i dont think its photorealistic enough to match the other
  assets". Between the versions of the new one: "Go with the one you believe is more realistic".
- **Now** the low grass, green and dry, is Poly Haven's Grass Medium 02 (CC0), set together into patches a metre wide (`tools/plants/make-plant.py`). Over it stands a taller one with leaves up its stalks and seed heads: grown by us
  (`tools/plants/grow-grass.py`), and dressed in the scans' own blades and heads (`blade-skins.py`), as the spruces wear scanned needles and bark.
- **Colours** as the meadow had them, matched by what the game prints of each kind when it starts.
- **Thick and low:** the scans' blades are as broad as Quixel's (half of the leaf under 2.3 mm; Quixel 2.6 and 2.9). They are used 1.5 times as large, and half as tall (`tall`), so that the blades are broad and the meadow isn't high.
- **Turned down:** painted blades, however well shaped; Grass Medium 01, which stood as dark rosettes.
- **Trap: a scan's black background.** The picture halved for the distance mixed it into the blades: near grass was too dark, with a light band behind it in the evening. What lies around a blade has to have the blade's colour. After that the
  light is within 2 % of the exact one up to 25 m; beyond, 14 to 19 % too much.
- **Trap: a plant is set by its lowest point.** Stalks that hung below their foot lifted whole tufts off the ground.
- **Speed,** on foot, one run each: meadow 86 fps, slope 90, with things painted on the land from 0.6 times as far on (`land.seen`); 82 and 86 with 1. The grass before: 85 and 91 with 1. **Fewer, larger patches alone saved nothing:** what is
  larger is there from further off, so there were as many. The wanted 90 is still not held in the meadow.

## Shadow at the foot of the grass (2026-12-25)

- **The owner:** "the environment is lacking contact shadows ... more of the ground/grass shadows would be darker".
- **Measured** against the exact tracer, grass 1.5 to 2.5 m away: light and dark within it spread 0.56 stops, in the exact picture 0.62. Lost was the light and dark of single blades: thinner than a pixel, they had the light of their whole
  tuft (`land.leaf-pixels` 1, set for a grass with thinner blades). The eye's lifting of shade (`eye.dark-kept`) changes next to nothing there, and the deepest shadows were as dark as the exact ones.
- **Now** 0.5: 0.63 stops, at 3 to 4 m 0.50 (exact 0.45). Standing still the grass near the feet changes by 1.13 of 255 a frame instead of 1.00. With 0.25 or 0 nothing more is gained near, and at 6 to 9 m it gets too harsh (0.36, exact 0.22).
- **The rest was the ground's own colour:** turf as light as the grass on it, a green carpet. In the shade of a meadow lies soil and old litter: a third darker and browner now (the place's two turf layers, 0.050 0.041 0.024). By eye, not
  measured; the meadow from above was not held against the satellite's again.

## Ground in the meadow that casts small shadows (2026-12-25)

- **The owner,** on the darker soil above: better, but not what they meant: "the contact shadows and micro shadows dont feel as strong as i thought the path tracer and the realism we have would show".
- **The tracer doesn't lose them.** The smallest dark places, against the exact tracer: grass 1.02 times as light, stones 1.04, forest floor under cloud 1.00, forest floor in the sun 1.17 (not explained yet). Without remembered light or
  without the cap on bounced light it is no nearer. **The exact picture lacked them too:** the meadow's turf was a smooth sheet, bumps of 3 and 6 mm within 3 cm, where the forest floor has 12 and rocky ground 15.
- **Now** crumbly soil with last year's stalks lying on it, 2.5 mm above it: bumps of 11 mm (`tools/ground/`). As exact as before (1.02 and 1.05), 85 fps in the meadow as before (one run). In a trial with duller stalks, standing still changed
  0.65 of 255 a frame instead of 0.49.
- **Tried and dropped:** two to three times the turf's own relief (the same soft shapes, only taller); Poly Haven's Forest Leaves 04 (broad leaves, blue and orange under our tint); soil and turf as two layers (a place's layers lie
  beside each other, and the turf took nearly all of it), hence one ground made of both.
- Seen when looking down; across the meadow it is slight.

## Cloud shadows at full strength (2026-12-25)

- **The owner,** on pictures of both: "I want the more realistic option". `Effects::cloudShadowStrength` 0.6 -> 1: 0.6 let 40 % of the sun through every cloud, matched to another engine's pictures for the first renderer.
- Seen since: clouds lay real shadow on the mountains, and under a closed cover trees throw no sun shadows any more. **Fault it brings out:** under overcast the exposure rises and the sky goes nearly white (`open.md`).
