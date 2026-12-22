# Sky and clouds from physics (2026-12-22)

Replaces the noise clouds (2026-11-19-clouds-weather-design.md) and the
three-wavelength atmosphere. Status: the atmosphere is built; the clouds are
measured in prototypes, not yet built.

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
