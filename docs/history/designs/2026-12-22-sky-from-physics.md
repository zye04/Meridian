# Sky and clouds from physics (2026-12-22)

Replaces the noise clouds (2026-11-19-clouds-weather-design.md) and the
three-wavelength atmosphere. Status: the atmosphere is built. Grown clouds are
in the engine behind `--cloud-volume`, one kind of sky, moving; the noise
clouds are still the default. What is open is listed at the end.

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

## Finer clouds, softer edges, motion (2026-12-22, later)
The user's rule for this phase: realism first, whatever it costs; speed after,
without losing any of it.

Against real photos at the same angular scale, near clouds had 4-8x too little
contrast in detail of 2-4 px and 2-4x at 4-8 px; from 16 px they matched. The
same cloud at 25, 12 and 6 m (path traced): 1.5-1.8x more fine contrast per
halving. Noise added below the grid: none.

- `refine.cu` grows simulate's clouds on at a finer grid: 46 bytes a cell, so
  the whole 6.4 km block fits at 6.25 m (319 M cells, 14.7 GB), 1.5 s of wall
  per simulated second. One cloud alone fits at 3.1 m.
- Droplets: mixing with dry air takes droplets away and leaves the rest near
  their size, so extinction follows the water (it followed its 2/3 power).
  This frays the edges; it shows even at 12 m.
- The bricks keep how much water clear air lacks, below zero, and cut after
  filtering. Zeros there turned sheets thinner than a cell into rows of beads.
  Not the cause: heat and water carried by separate WENO weights (carrying them
  together changed nothing measurable; kept, as mixing demands it).
- Motion: a series of moments 5 s apart, each with its wind at 25 m. A point
  looks back along the wind into one moment and ahead into the next. Halfway
  between two it looks as sharp as either.
- The light traces through the clouds blended once a frame on its own grid
  (cloud_light_air.comp); blending at every step of every light ray took over a
  second a frame. The new pass is built but its cost is not measured yet.
- Haze: one transmittance for all colors turned far clouds blue against a tan
  sky. Now by color, for clouds and ground.
- Exposure: never below what a light meter gives in the open. Averaging a sky
  of white clouds to grey made them grey (150-165 of 255; photos 200-240).
- The grade's table was 65 steps over 20 stops, which banded clear sky: 129. The
  sky-view table banded it too, a row every 65 pixels: 384 x 432 now. What is
  left is under 0.7 of 255.

## Less liquid (2026-12-22, evening)
The user on the 6 m sky: "unquestionably better", still "smokey/liquidy". Two
causes found:

- WENO on the motion wiped out small eddies: against k^-5/3, 39 % of the energy
  was left at 4 cells and 18 % at 3, so curls stayed clean, as ink in water.
  Central sixth order plus half of fifth order upwind's damping (`DAMP=.5`):
  126 % and 103 %. The user liked the result at once.
- The box's closed floor at 812 m starved the clouds: updrafts fell from 9.6 to
  7.3 m/s in 4 minutes. A 12.5 m run down to the ground now feeds the fine one
  through its floor (SLICES, BELOW).

Also: samples between cells come from a cubic B-spline up close; straight lines
hatched soft cloud with the grid. Bricks grew to 11^3 samples for it.

The offline renderer's stand-in sky lights clouds with 0.46 of the sun in blue;
the engine's atmosphere gives 0.13. The user liked the bluer shade, so it is a
setting (`sky.cloud-skylight`), 1 by default.

Engine and game: exposure (`Exposure`) and the clouds' light and cost
(`CloudSettings`) are engine structs with defaults, registered as settings.
Which sky to load is the game's option.

## The curve, not the clouds (2026-12-22, night)
The same cloud in the engine and in the offline renderer, same view: their
linear light agrees (against the lit body: shade 0.476 and 0.482, lower body
0.79 and 0.82). The engine's picture still looked solid and liquid: AgX put
everything from half of white up at nearly one level, which is where clouds
live. `Grade::straight` is a camera's curve instead, straight to that share of
white and then rolling off (0: AgX). Alone it washed the
ground out (the forest's darkest twentieth went from 2 to 20 of 255, with
`--haze summer-hazy` to 32), so the game's grade also pulls the blacks down and
turns the blue back from violet:

| | forest darkest 5 % | middle | sd | cloud sd |
|---|---|---|---|---|
| AgX | 2 | 26 | 28 | 21 |
| camera curve alone | 20 | 47 | 22 | 31 |
| the game's grade now | 1 | 37 | 26 | 32 |

## Not the grid, not the droplets, not the feeding (2026-12-22, small hours)
Clouds near and overhead are still soft. Tried on one cloud, path traced:
- 3 m instead of 6 m: no more contrast at any size (4-8 px: 0.005 both). So no
  finer grid for near clouds.
- Droplets that shrink instead of vanish as dry air mixes in, all the way: as
  foggy.
- Feeding through the floor: right. Fed and grown from the ground agree on edge
  width within 1 m at every height, in a box 3.2 km wide. In one 1.6 km wide
  they don't, because its sides starve the cloud: don't judge clouds in it.
- Thin following and added small eddies at the floor: no change.
What makes them soft is not found.

## Other skies, and two at once (2026-12-23, early)
Recipes in tools/clouds/README.md; each about ten minutes long.
- Stratocumulus at 6.25 m: a broken deck, a sea of cloud from above.
- Altocumulus, 12.8 km wide at 12.5 m, 4 km up: rounded cells. A weak lid lets it
  dry out within an hour and a half.
- Cirrus and cirrocumulus, 25.6 km wide at 25 m, by `refine` built with -DICE.
  Unstable moist air gives cells; calm air with wet pockets over drier, slower
  air gives hooked streaks.
- `--cloud-volume` twice: a low and a high layer, each with its own light. The
  picture takes them nearest first; the higher dims the sun for the lower by
  1 / (1 + 0.1 depth), spread light included, and shades the ground.

## Dusk and night (2026-12-22, morning)
- The moon lights everything in the sun's place once twilight on the ground is
  fainter than its light (about 9 degrees under for a high full moon); all light
  is counted relative to the main one, so shaders still say "sun". The other
  light keeps its sky and haze. Its phase follows from where the two stand.
- Stars follow the real count by magnitude but not the real sky; they are drawn
  after the upscaler, which takes single points for noise.
- A low sun lights the sky far more than the ground, so a light meter on the
  ground blew out the sky: `exposure.glare` bounds the brightest twentieth.
- Channels rolling off one by one turned orange clouds yellow: `Grade::hueHold`.

## Beams and rows
- `cloud_rays.comp` takes from the haze the sunlight clouds keep from it (one
  fetch of the light grid a sample, any height), before the upscaler, which
  averages its noise. Light that comes through a cloud counts, spread evenly.
- The block of sky repeated every 6.4 km, in rows to the horizon. The plane is now
  cut into triangles with the block shifted at random around each corner. In the
  seams clouds shrink (water taken off the signed field) rather than fade, and
  the seams wander, or they cut clouds along planes. The light inside a cloud
  cut by a seam is still the whole cloud's.

## The softness up close: eddies the grid can't hold
A solver loses swirls smaller than six cells or so: 40 m at 6 m cells, a hundred
pixels in a cloud overhead. That was the smooth, "liquid" look near by; the blend
between moments (within 5 %), the grid's own size and the feeding were not.
`cloudEddyPlace` carries the air on through six smaller sizes, by distances that
give the surface its measured fractal dimension, 2.35. How much, place by place,
comes from the grown wind: how far eddies one cell wide have turned in the few
minutes air spends in a cloud (`markWindTurbulence`): median 0.8 in cumulus, 0.4
in altocumulus and storms, 0.1 in cirrus, whose falling ice stays silky.

## The performance pass (2026-12-22, morning)
RTX 4080, two layers (cumulus under cirrus), moving, native 1440p, three views:

| | clouds | their light |
|---|---|---|
| before | 144 to 197 ms | 67 to 81 ms |
| after | 19 to 28 ms | 2 to 7 ms |

At DLSS Quality 10 to 13 ms, and 21 to 25 ms for the whole frame with the ground
path traced. What did it, each held against the full march (mean difference under
1 of 255 but for the first, 1.2 to 2, mostly its noise):
- One pixel of each 2 x 2 a frame, in turns, into the full history
  (`sky.cloud-block`). One of 16 leaves far edges speckled.
- Rays took 130 to 170 steps through clear air and 75 through dry parts of
  bricks for 25 that met water. Near cloud the eddies' reach had them crawl at
  half a cell; they stride two now, and two half cells where a brick is dry.
- Steps as long as the thinnest cloud allows (0.2 of the way light goes in the
  thickest): cirrus had cost more than cumulus. Its light grid likewise.
- The light: cells of 25 m, not 12.5; the layers take turns; the depth to the sun
  is a pass of its own (it was read while written).
- A new moment went up in one go with the GPU waited for: a frame of 55 to 63 ms
  every few seconds. It goes up in 32 parts now, one a frame; the worst frame in
  32 s is 31 ms, the median 26.
- The first steps toward the sun stay fine whatever the grid, or crevices blur.

A review by another model (Gemini) found: clouds past the horizon missing from
inside the layer, light left where cloud had been, tile corners wrong far west of
the wind's offset, clouds' haze without the second light, falling ice leaving its
heat behind, stars bunched toward a cube's corners. All fixed.

## The weather chooses (2026-12-22, afternoon)
Families of skies (cloud_cover.h), so that how much cloud there is and where follow
the weather. Before, a sky had one amount all over: cumulus 30 %, the deck 85 %.
- Grown for it: small cumulus (20 % cover, clouds a kilometer wide), broken cumulus
  (38 %; 56 % on the coarse grid: finer clouds mix away more of themselves).
- The amount is a logit-normal field over the tiles, waves of about 60 km, whose mean
  is what the weather asks for. Between two skies' covers each takes its share of
  tiles. Checked against satellite pictures by eye only.
- Storms are as wide as their tiles, whose borders cut them: they lie centred.
- Storm files wrote clear air as nothing: edges followed the 100 m cells in steps, and
  thin rain ended at bricks' borders in straight lines. They write what it lacks now.

## The second performance pass (2026-12-22, afternoon)
Goal: 90 to 120 frames a second, path traced, 1440p at DLSS Quality. Six views; the
mean of a view's last 48 frames.

What was measured before believing it, and what turned out wrong:
- Rays through clouds took 120 steps through clear air for 9 through cloud. Fewer steps
  (51) gained nothing: they are cheap.
- The passes after the march: 0.1 ms, not the 4 ms first read off the profile.
- The march was 310 KB of code and 128 registers, two thirds of it the noise clouds'.
  Without them 90 KB and 96, and 4 % faster.
- Marching a quarter of the rays took half the time: some 3 ms go to the longest rays
  alone, with the GPU nearly idle.
- One more place in the code that traces a ray made path tracing 40 % slower.
- What a march costs goes by its steps inside cloud: at half a cell everywhere the
  broken sky took 13.3 ms, at the lengths kept 9.0, twice as long 7.8.

| step | mean of six views | gain | setting |
|---|---|---|---|
| before | 24.5 ms, 41 fps | | |
| far clouds read from their light's grid | 22.7 | 1.8 | |
| the ground's shadow from its map in bounced light | 21.9 | 0.7 | |
| light remembered, bounced rays past whole trees | 21.3 | 0.6 (forest 3) | `path-tracing.memory` |
| the clouds' light by the second, only cells whose turn it is | 20.1 | 1.7 | `sky.cloud-light-rate` |
| cloud shade in maps that move with the clouds | 20.0 | 0.5 in haze | `sky.cloud-ray-steps` |
| clouds looked at 8 times a second, not every fourth frame | 17.8 | 2.2 | `sky.cloud-looks` |
| paths cut in two, the bounces beside the cloud march | 16.0 | 1.8 | |
| longer steps in far cloud, the clouds' light beside the march | 15.1 | 0.9 | `sky.cloud-stride` |
| distance maps twice a second, coarser light in high clouds | 14.4 ms, 69 fps | 0.7 | `sky.cloud-light-cell` |

Tried and dropped: a second, short ray for bounces off moving branches (they came out
black without it; the bounce now starts from the same spot on the still tree); looking
up fewer tiles; steps no longer than a texel.

## Even frames, and rays where they count (2026-12-22, late afternoon)
Wanted: clouds with their light in 2 to 3 ms, and even frames: the 1 % and 0.5 % lows count as
much as the mean.

- Every fifth frame took 4 ms longer. Five skies took turns to be lit, all cut into as many
  parts, and one has most of the work. Now a sky has parts and turns by the cells that
  hold cloud (`lightWork`); at most one brings its air up to date in a frame.
- What lies above a cloud (the higher layers' shade, the air) is looked up every 25 m and 1 % of
  the way, not each step: 0.5 to 1.4 ms, no difference to see.
- `clouds_plan.comp` lists the blocks to march. `clouds_resolve.comp` halves how often a block is
  looked at, up to `sky.cloud-rest` times, where clouds are even and didn't change since; back
  to every turn at once where they aren't. Against every pixel marched in every frame, mean
  error (of 255), before and now: scattered 0.58 and 0.61, from above 0.87 and 1.02, broken 0.93
  and 1.52, turning 0.94 and 0.95, flying 1.23 and 1.34. The order of views in a run alone
  moves these by some tenths. Gain: 1.3 to 3.2 ms.
- In a view that moves, blocks that rested hold another place's clouds. Where all around rested
  the history isn't held to them: they left speckles on cloud edges.
- A ray that took many samples in cloud has its mean: its steps grow, twice as long after 48
  (`kCloudManySteps`): 0.6 ms.
- A block that rests because nothing changes gives its looks no more weight for it: their noise
  stayed as a pattern of dots in dim, even cloud. The mean error didn't show it, the eye did.
- Skies' memory is made and given back on threads of their own; textures and the parts of
  models are read on all processors.

The pinned benchmark (`tools/benchmark.sh`: a minute's flight while the weather turns), at DLSS
Quality:

| | mean | 1 % low | 0.5 % low | worst frame |
|---|---|---|---|---|
| before | 72 fps | 51 | 50 | 22 ms |
| after | 83 fps | 64 | 63 | 17 ms |

- The clouds' light goes over the grid twice a second, not four times (`sky.cloud-light-rate`):
  0.5 ms; after 8 s of moving clouds no further from the quickest rate than noise.

What is left, measured apart (scattered, from above, broken): the march 6.6, 4.6 and 5.9 ms, the
clouds' light 1.8 at four times a second. With next to no rays the march still takes 3.2 to 3.8:
its longest rays, one step after another, the GPU nearly idle. The bounced rays and the light
beside it fill some of that.

Tried and dropped:
- Looking for cloud in a loop of its own, so that rays of a group light their samples together:
  the same picture, 1.6 times slower. Rays differ too much in how far they look.
- Reading the steps toward the sun together, not one after another; three times longer ones;
  blocks listed along Morton's curve: nothing gained.
- Steps up to three times longer where the last sample was all but clear: 0.2 to 0.9 ms, but a
  fifth more error, twice as much where it is worst.

Not tried: the march on a compute queue of its own, beside the frame's other work, from the
depth of the frame before. That would hide the longest rays' time instead of shortening it.

## Less to do, not more beside it (2026-12-22, evening)
Wanted now, path traced at 1440p: 60 frames a second at native and 90 to 120 at DLSS Quality,
with room for what is still to come (13 and 9 ms for what there is). A headless reviewer
researched techniques; its report: `~/.cache/meridian-clouds/work-2026-12-22/research/`.

| pinned benchmark | mean | 1 % low | 0.5 % low | worst frame |
|---|---|---|---|---|
| native, before | 39 fps | 32 | 32 | 31.9 ms |
| native, after | 45 | 37 | 37 | 27.8 |
| Quality, before | 86 | 67 | 65 | 17.3 |
| Quality, after | 89 | 71 | 70 | 15.5 |

- A slow frame was given more to do. Below 48 fps every block of the clouds had its turn in
  every frame, above 54 one of two: native, at 39, marched 4.5 times the rays of Quality
  for 2.25 times the pixels. The share of blocks now follows the frame's time smoothly
  (`cloudBlockDue`), and a frame longer than a sixtieth of a second gets no more than that one.
  Blocks side by side have turns far apart (`cloudBlockOrder`): with turns alike, patches of sky
  a turn uncovers stayed empty for some frames.
- A brick's index entry holds its place in the atlas as it is read, without divisions, and
  which eighths of the brick hold any cloud: in the others a sample is none without the eight
  fetches a cubic filter takes, or their like. The same picture, 0.2 to 0.35 ms.
- Cirrus and cirrocumulus are grown anew at 12.5 m, not 25, in blocks of 12.8 km: fine fibres where
  there were soft streaks. In six of seven views 0.3 to 0.7 ms faster, straight up 1.4 slower;
  0.6 GB more memory at the most (14.0). Skies of one height must share a grid, hence both.
- Each region of the picture has an exposure of its own beside the whole's
  (`local_light.comp`, `exposure.local-*`): a bilateral grid keeps bright cloud and the dark hill
  before it apart. White in the sky over the dark hillside went from 9.4 to 0.0 %, with
  the picture's mean and the forest as they were. Starting nearer to grey (1.3 stops)
  turned the clouds of ordinary views grey.

The table's "after" is a build whose turns left holes; as committed (58ff861a): native 44 / 36 / 36,
Quality 85 / 64 / 63. It had been faster for doing less.

- Rays look at the ground no finer than a quarter of a pixel, bounced ones no finer than
  their spread needs (`terrainRayFinest`): from above the first surface takes 3.5 ms, not 4.1; two
  of four views pay 0.2 to 0.3 for the longer shader. The picture is the same to within noise,
  still and moving; at half a pixel it isn't. Now native 45 / 36 / 36, Quality 87 / 66 / 65.

Tried and dropped:
- One search for the ground for 8 x 8 pixels before each has its own: 0.3 ms from above, nothing
  once those stop at a pixel's size.
- Blocks of clouds in fours that have their turns together: no faster, worse in motion.
- The march on the card's compute queue, from the last frame's depth, so that only the clouds'
  resolve waits for it. Beside the upscaler both took as long as one after the other: at
  native 42 fps against 45 without. 2 ms better in the forest, 1 ms worse turning, and wrong
  clouds at the edge a turn brings in. The patch: `beside-full.patch` in the folder above.
- Leaves without an alpha test in ray tracing (opacity micromaps' most): nothing. Ours are
  geometry, not cut-out pictures.

### Where a cloud ray's time goes (2026-12-22, night)
Counted per ray at Quality (scattered and broken sky): 114 and 117 steps; 55 and 67 close looks
(wind, eddies, bricks), of which 36 and 60 find no cloud; 20 and 8 samples in cloud. In fair and
scattered skies 18 of the 20 are in the high clouds. Of the lanes of a group 62 % are busy at a
step, half in cloud. Steps taken: a twentieth of the rays over 255, the longest 640.

Timed apart: no rays, 0.0 ms; a few thousand, 1.5 ms at 64 steps at most, 2.7 at 192, 3.0 without a
limit; all of them 6.0. The haze before the clouds: nothing.

Each of these left the picture as it was and the time too, within 0.4 ms either way:
- A map of clear air at 25 m, with each place's own turbulence: a third fewer close looks
  (`near-map.patch` in the work folder).
- Hops through clear air in a loop of their own, 4, 8 or 16 at a time.
- Rays in lists by what they cost the last time, the dearest first (`by-cost.patch`).

So neither the looks that find nothing, nor waiting for each other, nor the order are what it
costs: the samples in cloud are. Fewer of those is what is left.

### High clouds in a picture of their own (2026-12-22, night)
Without any high clouds the pinned flight ran at 101 fps at Quality and 52 at native, against 87
and 45: they had most of the samples in cloud. Seen from far below (2 km and more) they now have
a picture of their own (`sky.cloud-far`, `farCloudLayer`), marched as if nothing stood before
them, each pixel looked at twice a second (`sky.cloud-far-looks`), not eight times, and laid
behind or over the others by distance.

| pinned benchmark | mean | 1 % low | 0.5 % low | worst frame |
|---|---|---|---|---|
| native, before | 45 fps | 36 | 36 | 29.2 ms |
| native, after | 49 | 36 | 36 | 29.2 |
| Quality, before | 87 | 66 | 65 | 15.9 |
| Quality, after | 93 | 66 | 66 | 16.4 |

Mean error against every pixel in every frame (of 255), before and after: scattered 0.54 and 0.64,
straight up 0.47 and 0.66, ground 0.45 and 0.48, turning 0.71 and 0.91, walking in the forest 1.59
and 1.44; where it is worst, about as before. 65 MB more at Quality.

- Half as fine and four times as often costs the same and blurs the fibres (0.86, sharpness 0.97).
- What a turn uncovers has its turn at once; by its place in line the edge stayed wrong.
- In a view that moves a look counts no more for being rare, or its noise replaces all before.
- No surface ever shows them: no ground here reaches so high, and what their picture holds behind
  one may be old.

## Realism: ice, dusk, haze, exposure, the hour (2026-12-22, late)
Judged by the light before exposure and grade, against measured values; then by fourteen moments of a
day, each toward the sun and away from it.
- **High clouds are tufts** (cirrus uncinus, after photos the user chose): heads apart from each other,
  short tails, eddies of 3.5 km at 1 m/s. Streaks all one way looked like motion blur from below, the
  cirrocumulus too: it is out of `presets/skies.json`. Strong eddies of 900 m smeared all to haze. A
  sky of one moment gets the fine eddies in full and looks chalky: preview with several.
- **Ice** scatters as rough crystals do (mean cosine 0.75, measured 0.73 to 0.76; droplets 0.86), from
  6 to 7.5 km up: 16 times the droplets' light at 90 degrees, a third near the sun.
- **Dusk:** each cell of the light grid keeps how much of the sky's light began in the sun's half
  (`cloudGlow`); the halves have their own colours. A first try took the direction light arrives from:
  wrong in thick cloud, where it has turned many times. Only gathered with the sun under 30 degrees.
- **Haze:** the look had an optical depth of 0.005, for matching another game's pictures; Europe's
  means are 0.06 to 0.16. Now 0.06 (`--haze fair`). At 0.10 low clouds lose their sunset.
- **Exposure:** the brightest twentieth could always reach white, at dusk too: `exposure.glare-fade`
  lowers that by 0.2 EV for each halving under a daylit cloud. EV100 just after sunset 8.7, now 9.7
  (photographers' tables 9 to 11); by day nothing changes.
- **Night sight** (`exposure.night-sight`): under 0.15 cd/m2 colours fade toward blue.
- After a jump in time the path tracer kept a sample of the old sky for 300 frames: its memory stays
  empty for 12 frames now.
- **The hour** (`heavens.h`): sun, moon and stars from latitude, date and the moon's age.

- Light remembered by the path tracer fades with the daylight each frame, and is stored relative to it:
  land glowed at every nightfall, and dim light was a handful of whole numbers, speckled.

What it costs, pinned benchmark (mean, 1 % low, 0.5 % low): native 49 / 36 / 36, now 47 / 34 / 34;
Quality 93 / 66 / 66 (95 / 69 / 67 measured again that evening), now 90 / 62 / 61; with a day of 48
minutes running 89 / 60 / 57. The denser high clouds +0.5 ms and the sky's two halves +0.4 before savings:
the halves only with the sun under 30 degrees, steps through ice 40 % longer (80 % saved 0.2 ms more
and doubled the error toward the sun).

### Smaller cloud files, for later
Nine series, 120 GB. A brick stores 11^3 samples for its 8^3 cells, the rest being its neighbours':
rebuilt at load, the files would be 2.6 times smaller and lose nothing. A disk that compresses with
zstd:3 already keeps them in some 56 GB (samples of 128 KiB): what is left to gain there is unmeasured.

### Night, for a session of its own
Seen on the way, not solved: clouds around a full moon are brownish; land under one is nearly black;
no light but moon, stars and airglow; the stars are spread by chance, not the real ones; the Milky Way
is a band of noise; `exposure.dusk-most` (4 EV) sets how dark a night looks, and was never judged.
The moon takes over from the sun, and gives it back, in soft steps of some seconds (day 172, moon 12 days
old: 20:32, 21:05, 21:22); when it sets (01:40) the clouds lose its light at once.

## Open
Measured or seen, not solved, not solved. How to solve them is not decided.
- A storm's rain ends in faint upright edges where its tile does, seen against the light
  under an anvil (at the finest march too), and is a little darker at normal steps than at fine ones.
- Clouds far off are a little soft: read from the light's grid, and by turns.
- A series ends by dissolving into its start (`sky.cloud-loop-fade`, by fourth powers: by even
  shares a tenth of a thick cloud stayed opaque to the end and then vanished).
- Storms are grown at 75 m; the finest that fits the GPU, still smooth up close.
- Between 38 and 86 % low cover there is no sky of its own, only tiles of both.
- Skies of one family repeat their few minutes at the same time in every tile, and
  there is one storm: seen from high above they are all alike.
- The light grid takes tens of frames to settle when the sun jumps.
- Low clouds in the earth's shadow at dusk are lit by the mean of the sky, not
  warm from one side and cold from above: they look flat.
- Up close (under 500 m or so) the insides of cumulus are smooth: the eddies
  roughen edges more than shading.
- The stars are not the real ones.

## Checking against the reference
Capture the engine with `--freeze-time --game-time 0` (the block then starts
at world 0, 0), to a `.pfm` view for linear light. In `reference`: X and CY
are the engine's x and z, HEIGHT its altitude less the ground's (the engine
prints the layer's range at load), YAW and SUN_AZIMUTH atan2(z, x) of the
direction, FOV the same; its picture is mirrored left to right. Its sky and
ground are stand-ins, so compare sunlight alone. Judge crops at full size:
the blotches did not show in shrunken pictures.
