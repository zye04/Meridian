# Sun cascade ladder: ratio 2 instead of ratio 4

Status: decided (director, 2026-12-02 evening: option A, grow the array bound; one code path)
Amended 2026-12-03 night (director): the ladder ends at 1280 m and keeps the quad layout's 5120 m as its last cascade (8 cascades): with two far-cells cascades (2560, 5120) the costly far-cell re-render came about 3x as often in a straight flight (cascade 7 re-centres every ~330 m, cascade 4 every ~650 m).

## Why

The user, flying in: "popping on trees when I am flying from a further
point to a closer point"; tree shadows go from smudges to sharp
(`.superpowers/fable-review/reports/user-2026-12-02-evening/` 5-7).
Cascades are 20 x 4^i m in radius (20, 80, 320, 1280, 5120) at 2048^2,
texel 2.5 R / 2040: 2.4, 9.8, 39, 157, 627 cm. Every cascade filters with
the same 3x3-texel tent (7 cm, 29 cm, 1.2 m, 4.7 m, 19 m wide), so inside a
cascade a shadow's blur grows on screen as the camera nears, then drops 4x
at 80 m and 320 m. The sun's own penumbra (0.53 deg, ~9 cm under a crown
10 m up) is under the tent from cascade 1 outward, so a world-space filter
keeps the step; `--cascade-blend 0.5` only moved it (decisions.md
"Cascade blend band"). Texel density is the lever: Unreal's VSM keeps
texel to pixel within 2x over 17 clipmap levels, the author's "rather high
resolution VSM".

## What

`--cascade-ladder on` (default off): 9 cascades of radius 20 x 2^i m (20,
40, 80, 160, 320, 640, 1280, 2560, 5120) at 2048^2, same sizing rule
(H = 1.25 R + 4 texels). Off: the 5 cascades of today, bit-exact.

| radius (m) | 20 | 40 | 80 | 160 | 320 | 640 | 1280 | 2560 | 5120 |
|---|---|---|---|---|---|---|---|---|---|
| texel (cm), ladder | 2.4 | 4.9 | 9.8 | 20 | 39 | 78 | 157 | 314 | 627 |
| texel (cm) at that distance today | 2.4 | 9.8 | 9.8 | 39 | 39 | 157 | 157 | 627 | 627 |

Effect: at every distance the texel is at most today's and half of it in
every second octave; steps between cascades are 2x, not 4x.

Rules that today hang on "cascade 4" or "cascades 0-3" become rules on the
radius, so both layouts share them:

- Far cells cast (`shadowFarCells`) in cascades with radius > 1280 m
  (today: cascade 4 only; ladder: cascades 7 and 8). Casting every tree
  as clusters out to 2560 m is what cost cascade 4 its 51 ms re-render.
- `--shadow-scroll` scrolls every cascade that casts clusters (today 0-3,
  ladder 0-6).
- The voxel sun lookup's offset ramp (voxel_shading.glsl) uses the last
  cluster-casting cascade, not `kShadowCascades - 2`.
- `crownFootprintWeight` (crown.glsl): `kCascadeRadiusPerDistance` (2, the
  geometric middle of a cascade spanning d..4d) becomes sqrt(ratio), read
  from cascades[1].radius / cascades[0].radius, so the crown fill and
  `--voxel-leaf-ambient crown` keep their switch distances in meters.

## Data

- `kShadowCascades` 5 -> 9 as the array bound (C++ and common.glsl); a
  per-frame count `sunShadows.count` (or `valid` = 0 past it) picks the
  layout. `SunShadowCascade` is 48 B: SceneData +192 B, every offset after
  `sunShadows` moves (static_asserts updated). Needs the director's slot
  window (palette and shade are landing fields at the end tonight).
- Renderer arrays sized by `kShadowCascades` (renderer_impl.h, 13 arrays,
  shadow scene buffers 2 x 9 per frame in flight), readback slots
  1 + 2 x 9 DrawCounters, the `cascadesRead` mask (18 bits), 4 more
  bindless textures.
- Cull lists: cascades render one after another and share the scratch
  lists; the per-cascade need (`cull list need, cascade i`) gets 9 lines.
  No list cap changes: a ladder cascade covers a quarter of the area of
  today's cascade at the same texel.

## Cost (estimates until measured)

- VRAM: +4 maps x 2048^2 x 4 B = +64 MiB (resident; no transient change).
- Frame, standing still: the same; a receiver samples one cascade, two in
  the blend band (the band is a share of each cascade, so the share of
  pixels in a band is the same).
- Moving, `--shadow-scroll on`: 7 scrolling cascades instead of 4; each
  strip is a map edge times the shift, each cascade shifts once per half
  its margin, so per meter flown the strips' texels double and their
  casters roughly double. Sprint p99 is 1.10 ms today (decisions.md "Sun
  cascades scroll"): estimate about 2 ms. Without scroll (`--shadow-scroll
  off`, the default): a full re-render of 9 cascades instead of 5 when the
  camera passes half a margin, worse lows. So the ladder is meant with
  scroll.

## Proof

One fly-in launch (lone hornbeam, the seam lane's `fly3.sh`, placement on
if startup allows) with the ladder off / on: the tree shadow's
blob-to-dapple change at 80 m becomes two half steps at 80 and 40 m; one
still view inside no band unchanged within the floor; VRAM `Loaded:
resident` +64 MiB; `GPU passes:` sun shadows in the fly.

## Not in scope

The tent width, the depth bias per texel, a physically based penumbra
(PCSS), VSM proper.
