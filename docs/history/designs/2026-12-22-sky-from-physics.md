# Sky and clouds from physics (2026-12-22)

Replaces the noise clouds (2026-11-19-clouds-weather-design.md) and the
three-wavelength atmosphere. Status: the atmosphere is built. Grown clouds are
in the engine behind `--cloud-volume`, one kind of sky, one moment of it; the
noise clouds are still the default. What is open is listed at the end.

## Why
The noise clouds read as smooth lumps: one size, no common base, no crisp
domes, no torn edges. Dusk is magenta. Cloud shadows streak near the horizon
and a seam cuts the clouds from inside the layer.

## Clouds: moist air, simulated
Boussinesq large-eddy simulation: velocity, liquid water potential
temperature, total water; condensation where the air saturates; pressure by
FFT in x and z and a tridiagonal solve in height; RK3; periodic sideways.
Case: BOMEX (Siebesma et al. 2003, table B1). Prototype on the RTX 4080:

| Grid | Domain | Speed (simulated / wall) | Look |
|---|---|---|---|
| 50 m | 6.4 km | (CPU) | lumps, but common base and towers |
| 25 m | 6.4 km | ~100x (WENO), ~180x (Koren) | right shapes, soft edges |
| 12.5 m | 3.2 km | ~29x | good at a distance |
| 6.25 m | 3.2 km | ~2x | convincing cauliflower tops; still soft zoomed in |

- Cloud cover 13.5 % at 25 m with WENO; the published models give 8-17 %,
  mean 13 %. Bases: half within 50 m of the lowest 5 %. Extinction 0.05-0.17
  per m.
- WENO-Z 5 for transport: much more small structure than the Koren limiter,
  1.6x the time.
- Noise below the grid only roughens outlines. Detail has to be simulated.
- About 1.3 % of the cells hold cloud.

Decided (2026-12-22, after the user's photo gallery: cumulus, storms with
anvils, stratocumulus, altocumulus, cirrus): simulate ahead of time, play back
moving. A storm needs 15 km of height and tens of km of width, out of reach
live at the detail wanted. One solver, one atmosphere per kind of sky; cooked
as sparse bricks (about 1 % of the air holds cloud) at intervals, moved with
the simulated wind in between; the weather picks and blends. What it gives up:
clouds that answer the land below them. That can come back as a coarse live
grid that only steers where the cooked clouds stand.

The solver for this adds ice, precipitation and its fall, thinning air
(anelastic) and cooling at cloud tops, after Khairoutdinov and Randall (2003).
First atmospheres: BOMEX (trade cumulus), ARM (Brown et al. 2002, cumulus over
land), DYCOMS-II RF01 (Stevens et al. 2005, stratocumulus), Weisman and Klemp
(1982, thunderstorms). Altocumulus and cirrus after those.

## Light
Reference: null-collision path tracing with the droplet phase function of
Jendersie and d'Eon (2023), droplets 16 um across. The engine's clouds are
judged against it.

## Atmosphere: four wavelengths
Three wavelengths (680, 550, 440 nm) miss ozone's absorption peak near
600 nm: at sun -4 degrees the zenith's red is 0.91 of its blue, the full
spectrum gives 0.42. Four wavelengths (440, 510, 570, 630 nm) and a fitted
3x4 matrix match 48 wavelengths on conditions left out of the fit (single
scattering): 0.6 % rms of the luminance for the sky, 0.4 % for the sun's own
light. Today's three: 56 % for the sky. Built: sky/spectrum.h, atmosphere.glsl.

## The band at eye level inside the clouds
The noise clouds' march has 128 steps for the whole way through the layer and
widens them when that isn't enough. From 2600 m, inside the layer, a level ray
stays in it for 167 km, so its first samples lie 1300 m apart (1800 m at -0.5
degrees) instead of the intended 60 m: a smeared slab. Just below, rays leave
through the layer's floor and the length drops from 232 to 81 km between -0.5
and -1 degree: the hard line.

The new march must never widen its steps near the camera: step by the
distance, skip empty air by a coarse map of where cloud is, and stop where the
haze hides the rest. The view from inside the layer ("inside", 2600 m, broken)
stays in the checks.

## Grown clouds in the engine (2026-12-22)
`--cloud-volume`: cloud_volume.h, cloud_volume.glsl, cloud_light.comp. One
moment of a 6.4 km block at 12.5 m (12 MB), repeated sideways, drifting.
- March: empty bricks are jumped, steps of half a cell, coarser levels as the
  ray widens. No step budget spread over the view, so no band at eye level.
- Light: a 25 m grid over the block (256 x 256 x 75) holds the light scattered
  more than once and its mean direction, for the sun and for the sky apart.
  Every cell sends rays of up to 24 turns that end in the grid itself. One
  turn per pass did not work: thick cloud needs hundreds, the grid never
  filled and kept the last sun's light.
- Against the reference path tracer (sun only, linear, 64 x 36 blocks of
  opaque cloud): correlation 0.97 at sun 65 degrees, 0.95 at 21 degrees
  (0.78 and 0.52 with one turn); 10 % darker overall, cause not found.
  Those were measured before the filter below, not since.
- Filter: each light cell is averaged with its neighbours, or its own rays'
  noise shows as blotches. A close-up at sun 21 degrees against the reference
  (contrast at 4-8 px; correlation): reference 0.085; no filter 0.087, 0.25;
  narrow bell (kept) 0.068, 0.30; wide bell 0.061, 0.29. The reference is soft
  up close too: the crispness missing is the clouds' own 12.5 m detail.

## Open
Measured or seen, not solved. How to solve them is not decided.
- Close clouds look soft. The user judged a wider light filter "overly soft"
  and liked the texture before it, but that texture was mostly noise.
- From 5000 m the 6.4 km block repeats in visible rows.
- The clouds drift but don't change shape.
- One kind of sky is in the engine. Stratocumulus (DYCOMS) and storms with
  anvils grow in the solver; storms were only seen at 150 to 300 m cells.
  Altocumulus and cirrus have no atmosphere set up. The weather doesn't choose
  among skies, and with grown clouds it no longer sets the cover.
- The light grid takes tens of frames to settle when the sun jumps. At DLSS
  Quality (1440p out) the clouds pass is 4.4 ms and the light 6 to 12 ms on
  top until it settles, then nothing. Native is not measured.
- The view from inside the layer (the band above) has not been looked at with
  the grown clouds.
- The rest of the sky: dusk is too bright (exposure), there is no moon, stars
  or airglow, the haze is not shaded by clouds.
- A 6.25 m, 3.2 km block was being grown when this was written; not judged.

## Checking against the reference
Capture the engine with `--freeze-time --game-time 0` (the block then starts
at world 0, 0), to a `.pfm` view for linear light. In `reference`: X and CY
are the engine's x and z, HEIGHT its altitude less the ground's (the engine
prints the layer's range at load), YAW and SUN_AZIMUTH atan2(z, x) of the
direction, FOV the same; its picture is mirrored left to right. Its sky and
ground are stand-ins, so compare sunlight alone. Judge crops at full size:
the blotches did not show in shrunken pictures.
