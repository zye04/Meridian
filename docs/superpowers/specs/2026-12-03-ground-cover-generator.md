# Ground-cover generator: dense meadow cover from the GPU, no assets

Status: in progress (lane ground, night 2026-12-03; director's ruling 02:40;
stages 1, 2 and 4 on main behind `--grass blades`; the user rejected the far
field 2026-12-03 15:15, redesign in "Aggregation" below, branch
day-ground-agg)

## Why

His meadow (`twitter-2026-11-25/2.jpg`, `3.jpg`, `7.jpg`) is a dense mat
with depth: dark between the blades, lit tips, clumps of different
height, grass to every trunk. Ours is the sward alone (a shaded terrain
colour), flat from the camera out. The user had two objections to earlier
grass: the look of the first procedural blades (2026-11-20, "horrendous")
and that the asset grass "covers too little ground" (2026-12-02).
Coverage is the engine's job; the blade is content. So this is the
engine's dense ground-cover **generator**: per-tile GPU generation, one
patch per mesh workgroup, density from the sward, covering every meadow
the sward covers. What a patch draws is a slot: procedural curved blade
clumps tonight, a scanned tuft atlas later when the user brings assets.

## Design

```mermaid
flowchart LR
  A[sward density bake<br/>R8 per geo texel] --> B[grass_patches.comp<br/>grid around camera:<br/>frustum, distance, density]
  B --> C[patch list + drawTasks count]
  C --> D[grass.mesh<br/>1 workgroup = 1 patch<br/>32 blades x 8 vertices]
  D --> E[grass.frag<br/>forward shaded, id 0,<br/>depth + motion + guides]
```

- **Generation** (compute, every frame): five nested camera-snapped grids
  of 0.375 m patches doubling per level, to 192 m. A patch is
  kept when its displayed box is in the frustum and the sward has cover
  there (`1 - exp(-density x coverScale)`, the bake the terrain already
  reads). Survivors append (x, z, level) to a list; the count goes to an
  indirect mesh dispatch, like terrain_select.comp. No placement, no
  instance ids (the 24-bit space is untouched), no CPU work.
- **Patch** (mesh shader, AMD GPUOpen 2024 layout): 32 blades x 8
  vertices (quadratic Bezier spine, 4 rows), 6 triangles each = 256
  vertices, 192 primitives. Blades from a hash of the patch and blade
  index: position, facing, height, lean. Continuous count by distance
  (`ceil(lerp(32, 2, ...))`, the last blade's width by `frac(count)`, every
  width by `max/count`) so cover stays and nothing pops.
- **Clumps** (Ghost of Tsushima, GDC 2021): Voronoi cells of ~0.5 m give
  each blade its clump's height scale, a lean away from the clump centre
  and a colour shift: height variation in the mat, not uniform carpet.
- **Width correction** (Jahrmann and Wimmer 2017): a blade is never
  narrower than ~1 render pixel; past that, fewer, wider blades. Against
  shimmer under jitter (decisions.md: sub-pixel blades flip coverage).
- **Shading** (`grass.frag`, a `GRASS` variant of mesh.frag): colour from
  the sward's own tint (`Terrain.swardColor` with its near/far scale) and
  per-clump variation, so near and far agree and the hand-over to the
  sward has no line; occlusion and sun dim toward the root (depth in the
  mat), the normal blends from the rounded blade toward the terrain normal
  with distance; sun visibility from the cascades and terrain march like
  the terrain (`traceSunVisibility`), the sward's shade light. Writes
  depth, motion (previous camera and `scene.previousWind`),
  the DLSS guides and the sun light for contact shadows; with the
  visibility buffer, id 0 (forward shaded, as the terrain).
- **Shadows**: not into the cached cascades (a later step; GoT and the
  Chlorophyll baseline also leave grass out); contact shadows act on it.

## Continuity (the user's merge condition, 2026-12-03 03:00)

"No frame may show where the grass ends." Built: five levels to 192 m
(6 m patches last), blades taller and wider with distance, and from 30 m
to 120 m the field converges to the sward it ends in: no per-blade or
per-clump variation, no heads, normals turned to the ground's by 80 m, no
root darkening, specular faded to 0.2 by 60 m (Fresnel at grazing angles
made the far field a sheet of sky sheen), albedo 0.45 of the sward's; over
the last 70 % of the range the blades sink into the sward. Measured with
`--effects grass=0` at the same pose (band means, on/off). Open: a hilltop
view across a valley, the ridgeline silhouette at 100-300 m (past 192 m
it is the sward's), the near green against the far meadow's.

## Aggregation (the user's rejection, 2026-12-03 15:15)

The user played main's generator: "the gradient you are trying to achieve is
not making the meadows look like the entire fields are covered with grass,
because it is clearly noticeable when they start, diminish and end". A grain
has no silhouette or parallax and hides nothing, so the eye finds the
hand-over however well band means match; from the air the field is a disc
around the camera. The "Continuity" section above is replaced by:

1. **Constant coverage, never a fade.** LOD by aggregation: with distance
   several blades become one tuft of the same height (count falls 4x per
   level, the tuft fans out the blades it replaces, from the same 256
   vertices per patch), so grass geometry covers the meadow at every
   distance. Nothing sinks, thins to gaps, shrinks or converges to the
   sward's colour (grassEndFade, the far albedo, the 1.5x height growth, the
   normal flattening and the 24x width cap go).
2. **Selection by 3-D distance.** A patch is a quadtree node of its level's
   64^2 grid, kept as a leaf when its parent would split and it would not
   (min distance from the camera to the node's box below R(l), R doubling
   per level): monotone, so every node decides alone, and from the air the
   fine levels vanish instead of drawing dense rings under the camera. The
   count falls 1 -> 0.25 across a leaf's range to meet its parent's.
3. **No end inside the view.** At 70 degrees horizontal (43 vertical) a
   1440p pixel is 5.5e-4 x d m; a tuft's width per pixel is the same at
   every level (both double), so the end is set by height: a 0.35 m tuft is
   1 px tall at ~640 m. Eight levels reach 1.5 km (48 m patches), where the
   tufts are under half a pixel tall; two more reach 6 km if a motion sheet
   still finds a ring.
4. **One shading at every distance.** Root-to-tip darkening and clump
   occlusion by the same law near and far; the near field comes down to the
   field's (his 2.jpg near meadow 0.19 of the sky, ours 0.49); far tufts
   take the pixel mean of the blades they replace.
5. **The grain** stays only as the ground under the grass; kept or dropped
   (~0.9 ms) by measurement once geometry covers everything.

Gate, all in motion, before "ready": walking at eye height across a meadow,
flying at 20-50 m looking down and forward, a climb from the ground to 100 m,
a fast turn; frame sequences and their frame-to-frame differences as contact
sheets: no ring, band or disc in any frame or difference, and no sparkle of
the 1-2 px far tufts under jitter.

Cost per added ring (estimate from 5 rings = 0.33 ms): up to 3072 candidate
patches, ~600-900 kept in the frustum, ~16 blades each: ~100k vertices,
~80k triangles, ~0.065 ms; far rings cost less raster.

## Staging

1. Static near field to 60 m, `--grass blades` (default off). Look gate by
   the director: a still meadow frame at 5-60 m beside his 2.jpg by 05:30;
   if by 07:00 the near field does not read better than the sward alone,
   the near field stays sward and the generator ships for 30-200 m only.
2. Rings to 200 m with coarser patches; colour hand-over to the sward.
3. Flower drifts as generated points on the existing hawkbit drift mask.
4. Wind from `scene.wind` with previous-frame positions (built, basic:
   decisions.md "Ground-cover generator"; the audit's sway is open).

## Budgets

GPU at the start view: aim <= 1.5 ms (stated per stage at 2560x1440).
VRAM: the patch list (16 B x at most 32768 patches = 512 KiB) and an
indirect count; no per-blade storage. GPU at w4: blades 0.33 ms plus the
sward grain ~0.9 ms in `scene terrain`, about 1.2 ms in all.

## Not in scope

Grass in the sun cascades, interaction (trampling, cutting), the asset
slot itself (only the interface stays open: patch -> what it draws).
