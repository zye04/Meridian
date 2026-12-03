# GI near field: screen-space visibility bitmask (`--gi hybrid`)

**Status:** in progress (on main behind `--gi hybrid` since 2026-12-02; motion
gates owed before any preset or default). Probes stay the default.

## Why

The Chlorophyll author splits GI into a screen-space near field (a
visibility bitmask that finds the blocked directions and gathers bounce
from last frame's lit surfaces, SSILVB) and a world-space far field, and
"adds the nearby bounce and lets the far field light through where the
near field is open" (FAQ "What do you use for GI?"). Meridian has the far
half (SH L1 probes, 2-32 m columns) and no near field: grass, trunk bases,
rocks and crown interiors get no contact occlusion and no near bounce, so
frames read flat at object size. This was the GI spec's unbuilt hybrid
(archive `2026-11-20-gi-design.md`, plan Tasks 6-8); the foliage triage
(`research/2026-11-23-gi-foliage-triage.md`) set radius <= 1.5 m,
probe light masked by the open directions, spatial-first filtering.

## Where it sits, and why not a post composite

```mermaid
flowchart LR
  subgraph N["frame N"]
    S[scene / resolve<br/>addAmbientLight] --> C[clouds, gi albedo,<br/>contact shadows]
    C --> T[gi screen trace<br/>half res, bitmask]
    T --> F[gi screen filter<br/>4x4 bilateral]
    F --> U[upscaler]
  end
  F -->|near field N:<br/>bent normal, depth; bounce B, V| S2
  subgraph N1["frame N+1"]
    S2[scene / resolve<br/>addAmbientLight reprojects<br/>into frame N's near field]
  end
```

- **Trace after contact shadows, before the upscaler** of frame N: depth,
  normal and this frame's lit HDR are all final there, so the bounce reads
  the lit image without reprojecting it.
- **Applied in the next frame's shading, inside `addAmbientLight`**, not as
  a composite over HDR. A composite needs the ambient diffuse the shading
  added (to remove the occluded share) and every one of the 8 colour
  attachments is taken with `--visibility on` (7 = visibility id). Inside
  `addAmbientLight` the merge is exact: the probe irradiance is evaluated
  along the bent normal and scaled by the open share, the near bounce is
  added, all before multi-bounce AO, leaf terms and haze. This is how
  Lumen merges its short-range AO with the screen probes
  (`LumenScreenProbeGather.usf` `EvaluateDiffuse`: probe SH evaluated at
  `lerp(bentNormal, N, AO)`, times AO) and what the author describes.
  One shading hook serves `--visibility on` and off (cluster_shading,
  voxel_shading, mesh.frag terrain, voxel.frag all call it).
- **Cost of that choice:** one frame of latency on the near field (the
  probes already lag a frame), and a reprojection per shaded pixel: the
  shading point is projected with last frame's camera, the 2x2 half-res
  texels around it are weighted by view-depth agreement, the tolerance
  divided by |N.V| as the depth across a texel grows at grazing angles
  (bilateral upsample and disocclusion test in one), and where none agrees the pixel
  falls back to the probes alone (V = 1, B = 0).

## The pass

- **Resolution:** half (1280x720 at 2560x1440 render). Each half-res pixel
  traces from the full-res depth at one fixed sub-pixel of its 2x2 block.
- **Inputs:** depth (D32, reverse-Z), the normal guide (scene attachment
  5, world normal; created whenever GI is `hybrid`, as the albedo guide is
  for GI), HDR (pre-exposed; divided by `exposure x sunIlluminance` so B
  is in the shading's sun-relative units).
- **Bitmask (Therrien, Levesque, Gilet 2023):** 32 sectors per slice,
  sector bounds uniform in the slice's cosine-weighted measure (the
  horizon angle theta from the projected normal maps to (1 + sin theta) /
  2), so the open share is the cosine-weighted visibility per slice (the
  slices around the view vector leave out the |sin theta| Jacobian, so
  occluders near the view direction weigh a little more: approximately the
  hemisphere's cosine-weighted visibility, exactly 1 when open). The
  horizon is measured from the geometric normal (from depth), not the
  normal-mapped one, whose tilted tangent plane would close sectors on
  open ground; the shading normal stays the merge's. Two
  slices per pixel, 8 steps per side, step distances quadratic in the
  radius. Slice angles from a fixed 4x4 interleaved pattern (16 angles x 2
  slices = 32 directions per block), not rotated per frame.
- **Radius:** 1.5 m in world, at most 1/8 of the screen height
  (projected), so a near rock does not march the whole screen; faded out
  between 60 and 100 m (the probes' 2 m columns take over).
- **Thickness:** each depth sample is a slab `thickness` deep behind the
  surface: 0.3 m + 2 % of its view depth (light passes behind a grass
  blade or a leaf, a trunk occludes; thin foliage is not distinguished by
  material tonight: no material id in the pass).
- **Outputs per half-res pixel:** the bent normal (world, the mean open
  direction), the view depth it was traced at, the cosine-weighted open
  share V as its own scalar (the length of an average of bent normals
  shrinks wherever they differ, which would darken open surfaces), and B: the bounce irradiance over pi, from the sectors
  each sample newly occludes, weighted by those sectors' share and the
  sample's own normal facing the pixel (light leaving the sample's front).
- **Filter (spatial first):** a 4x4 bilateral (distance to the centre
  texel's plane, from depth and its normal, and normal weights) over the 4x4 pattern's footprint, which removes the pattern
  without temporal history. No temporal accumulation tonight: the static
  pattern does not flicker, the render jitter varies the depth each
  frame and DLAA integrates that. A temporal pass is the dial if the
  result is noisy in motion.

## Merge (`addAmbientLight`, giMode 2)

    near = reprojected (bent, B, V)        // fallback V 1, B 0
    fade = 1 at 60 m -> 0 at 100 m
    N'   = normalize(mix(bent, N, V))      // Lumen's probe normal
    open = min(V, multiBounce(occlusion))  // the material's own occlusion
    E    = giIrradiance(probes, N') * open + B * pi
    specular occlusion = min(V, occlusion) // rough sky reflection

The material's occlusion (a tuft's darker base, baked crevices) sees the
same near blades the trace does, so V and it take the tighter, not the
product (2026-12-02: the product darkened the forest interior's floor
plants twice). No multi-bounce fit on V: B is the occluders' outgoing
light, all its bounces included.

V multiplies the probe light only: the analytic sky + ground fallback
outside the clipmap (beyond ~770 m) never meets the near field.

On a leaf (the leaf light's canopy term on, `sh.leafVisibility >= 0`) the
canopy term already closes the crown around the leaf and lights the closed
share by its neighbours, so the near field tightens it instead:
`leafVisibility = min(leafVisibility, V)`, no B, no specular occlusion
(the meadow controls: only this one moved the crowns). With `--leaf-light
gi-weighted` the canopy term's weight inside the clipmap is ~0, so the near
field does nothing on leaves there. With `--gi probes` the merge is skipped
(`giMode == 2` branch), the path is main's.

## Stability

Static pattern + spatial filter: a still view is identical frame to frame
(up to the jitter, which DLAA resolves). In motion the reprojection follows
the surface; disocclusions fall back to probes for one frame. Gates:
`tools/motion-gates.sh` and `tools/motion-clarity.sh`, hybrid against
probes.

## Budget (2560x1440, RTX 4080)

| Pass | Work | Target ms |
|---|---|---|
| `gi screen` | trace, 0.92 M px x 2 slices x 16 samples | 0.6 |
| (same timer) | filter 4x4 | 0.1 |
| scene / resolve | reprojected 2x2 fetch per shaded pixel | 0.2 |
| **Total** | | **<= 1.0** |

## VRAM

Normal guide (full res RGBA16F) 29.5 MB when not already made for Ray
Reconstruction; four half-res RGBA16F targets (raw and filtered, near field
and bounce) 4 x 7.4 MB = 29.5 MB. ~59 MB with hybrid, 0 otherwise.

## Out of scope

Replacing the probes; far-field cones; material-aware thickness; temporal
accumulation (only if the gates ask for it).
