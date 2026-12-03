# Forest patch proxies (far forest drawn per patch, not per tree)

Status: in progress (decided 2026-12-02 evening, director; plan
`docs/superpowers/plans/2026-12-02-forest-patch-proxies.md`; stage 1 thinned
on 2026-12-03, decisions.md "Forest patches: a shell from above, crown-scale
axis words")

## Decisions (2026-12-02 evening, lane far)

Answered by the director:

1. **Stage 1 is one 4 m level switching where a 4 m voxel projects to
   `kVoxelPixels` x `lodErrorPixels` (3.66 km at 2560x1440).** That is where
   the trees already draw their 4 m voxel roots, so the switch changes the
   lattice (tree-local to world) and the merge, not the resolution. Stage 2
   is the 2 m level at 1.83 km in a ring around the camera: the route's
   aerial ceiling (5.9 ms) needs it, and its memory (~650 MB crop-wide,
   estimate) needs the ring.
2. **Hard per-cell switch** (a cell is trees or a patch, never both), judged
   in a fly-in across the switch. A dither band only if the pop shows.
   Unreal's HLOD hand-over is a hard swap too (scout report
   `2026-12-02-evening-scout-unreal-far.md`).
3. **Bake at load** (`setPlacement`, CPU). Over 3 s it moves to the
   placement cache.

Decided in the lane:

- **Source: the trees' own 1 m far voxels** (`meshFarVoxels`, the full
  `VoxelPayload`: per-axis optical depth, albedo, transmission, normal
  moment, roughness), not the splat's 4 B voxels and palette. Per far
  prototype its meshes combine (`combineVoxelGrids`) and merge twice
  (`mergeVoxelGrid`) to a 4 m template in its own frame. Each placed tree
  deposits its template voxels into the world 4 m lattice at the nearest
  voxel: depths rotate with the tree (squared rotation weights), the moment
  rotates as a tensor, and the scale s widens the projected coverage by
  s^2. Coincident deposits combine as independent media (`combineVoxels`).
- **Hidden voxels:** per voxel the optical depth out of the patch along the
  six axes (`ClusterLod::voxelAxis`, as `bakeModelAxisDepths` does for a
  model), so `voxel_bricks.comp` skips voxels hidden from the camera by the
  same rule as a tree's; voxels deeper than `kVoxelHiddenDepth` from every
  direction but below are dropped at the bake (the far view never looks up
  into the canopy).
- **Path:** the patch clusters are one mesh (world lattice, identity
  instance `kPatchInstance`). Past the switch `cell_cull` skips the cell's
  trees and appends its patch clusters as work items to `cluster_cull`
  (phase 0, so they get the two-phase occlusion test and the retest), then
  `voxel_bricks` and the quads as any voxel cluster. No instance cull, no
  BVH traversal.
- **Clusters:** a cell's bricks grouped into clusters of at most 64 present
  voxels (one `voxel_bricks` workgroup's listing).
- **Range:** crop cells only; past `kFarSwitchPixels` the far cells stay.
- **Shadows and GI unchanged** (cascades 0-3 end at 1.28 km, cascade 4 casts
  far cells, the probes march the splat).
- **Flag:** `--forest-patches on`, default off; off builds nothing (no VRAM).
- **The switch is a screen footprint**, as his ("after a certain screen
  footprint individual instance data gets streamed out of the gpu"): a
  patch level draws where its voxel projects at `kVoxelPixels` x the LOD
  threshold. 3.66 km is that footprint for a 4 m voxel at 2560x1440; stage
  2's 2 m level falls out of the same rule at 1.83 km.
- **VRAM, stage 3:** he streams the instance data out of GPU memory past
  the switch; ours stays resident in stage 1 and 2 (the placed table, 24 B
  per instance). Streaming it out is the stage 3 saving.

Lane "fixed", 2026-12-02 night. No code yet. Every figure below is either a
measurement with its source, or marked *estimate* with its arithmetic. The
estimates hold until the premise test (last section) measures them.

## The author's way, and ours today

- Chlorophyll FAQ (`assets/reference/chlorophyll/faq-2026-11-26/faq.md`:81-83):
  "At far distances the HLOD system draws voxel proxies for whole patches of
  forest, so the renderer can stop processing every tree individually." Video
  description (second-hand, `docs/superpowers/specs/2026-11-21-chlorophyll-baseline.md`:22):
  past a screen-footprint threshold the per-instance data streams out and only
  a per-tile voxel hierarchy is traversed. Tiles are unique and built on the
  player's machine. Nothing is said about patch size, the transition, or how
  the far forest gets shadows or GI.
- Meridian draws every tree to the horizon as its own voxel hierarchy
  (`notes.md`: 98% of trees beyond 400 m at Part B). The cost is in per-tree and
  per-cluster work, not in pixels. Aerial-high on main after tonight's listing
  fix (`.superpowers/fable-review/reports/2026-12-02-bricks.md`:57-58, 259):
  - 676,642 drawn instances.
  - 3,639,499 voxel clusters, 10.9M bricks, 8.24M voxels.
  - traverse 3.41 ms and cull clusters 6.04 ms, together 9.45 ms.
  - voxel bricks 11.44 ms and voxel trees 1.00 ms.
  - The frame is 37.7 ms.
- The route's aerial segment (`tools/routes/parity.route` t = 48-60 s) after
  the listing fix: `aerial 267 45.8 26.0 21.84 voxel_bricks 4.87`
  (bricks report:214).
- Per drawn instance that is 5.4 clusters and 12.2 voxels, so 2.3 voxels per
  cluster. `voxel_bricks.comp` runs one 64-thread workgroup per voxel cluster,
  which leaves about 96% of the lanes idle at that range.

## Why the marched tile lost

The far tile tier (decisions.md "Far tile tier frozen: a marched tile costs
more than the trees it replaces"; report `2026-11-28-far-tier.md`; tag
`archive/far-tier`):

- **What it did.** It splatted the placement into static 4/8/16 m bricks,
  then **ray-marched each 64 m cell per pixel** in `voxel.frag`, three times
  per pixel: the view, a 32 m sun march and a sky march.
- **What it cost.** View a1, tiles from 1.8 km: GPU 31.91 → 32.94 ms. The far
  pass went 10.64 → 14.54 ms while voxel trees fell only 5.8 → 4.75 ms.
  - The floor with no shading was 5.1 ms (box raster plus view march over
    about 60k cells), against a gate of 1.0 ms.
  - VRAM rose by 663 MiB.
- **Why.** Its cost scaled with covered pixels × march steps × 3. A horizon of
  forest covers most of the screen, so it lost even where it removed trees.
- **Switch too late.** At the default switch no crop cell switched, because a
  4 m voxel reaches 1 px only at about 7.3 km.

## What differs here

A patch proxy is **one more level of the cluster DAG above the trees**. Its
clusters are ordinary voxel clusters, so they go through the same path as a
tree's voxel levels: cell cull, cull, traverse, `cluster_cull`,
`voxel_bricks` listing, `voxel_instance.mesh` quads, visibility id, and the
resolve shading once per pixel.

| | Marched tile (lost) | Patch proxy |
|---|---|---|
| Cost scales with | pixels × steps × 3 marches | listed voxels and clusters |
| Sun | own march | the cascades and far shadow map, like trees |
| Sky / ambient | own march | the resolve, like trees (GI probes) |
| Representation | brick volumes, marched | surface voxels as camera-facing quads |
| Removes | some voxel trees (5.8 → 4.75) | the instances, their traversal and their clusters |

Unreal's closest analogue is Nanite Assemblies, not HLOD:

- **Nanite Assemblies.** Each part instance's root cluster becomes an input
  of the assembly's next DAG level, and the DAG reduces above them
  (`Engine/Source/Developer/NaniteBuilder/Private/NaniteAssemblyBuild.cpp`:137-143;
  `ClusterDAG.cpp`:885-930, `ParentLODError` written back at :1601-1605).
  That is this design: the patch level's error is the trees' parent error.
- **HLOD.** World Partition swaps by streaming state (cell shown or hidden,
  `HLODRuntimeSubsystem.cpp`:623-660). Its only seam hiding is warmup frames
  (:32-50), with no dither. That is not a model for a screen-error switch.

## The proxy

- **Patch.** One 64 m far-field cell, the same grid as the far field and
  placement cells.
- **Levels.** Merged voxels at 2, 4 and 8 m (edge doubling, like a tree's
  voxel levels), plus a 16 m root. Voxels are world-aligned.
- **Source.** The far field's splat already holds every placed tree as 4/8/16 m
  bricks per 64 m cell, built at `setPlacement` from 1 m prototype templates
  (farfield.h:22-40). The build adds:
  1. A 2 m level from the same templates.
  2. Surface extraction: keep voxels with an empty neighbour toward any of the
     upper hemisphere's directions. The far view looks down or level, never
     from below.
  3. Packing of those voxels into 64-voxel clusters of 4^3 bricks with
     `VoxelBrickRef`. Material is the trees' mean albedo and coverage per
     voxel, from the palette slot, as the far field's scatter albedo is.
- **Selection.** A patch's level is drawn when its projected voxel edge is at
  most `kVoxelPixels` (2 px). The trees in that cell are skipped from that
  point on, with one test per cell in `cell_cull` (the instance list is never
  read). This is the parent-error rule, applied per cell rather than per
  tree, so a whole patch switches at once with no hole or overlap.
- **Past the crop.** Cells mirror like the terrain (MIRRORED_REPEAT). Mirrored
  patches are **instances** of the crop's patches with a mirror transform, so
  the horizon to 16 km costs no memory. Quads face the camera, so the
  handedness flip only changes the stored normals' x or z sign.

Switch distances follow from 5.47e-4 rad per pixel (70° horizontal over
2560 px), so a voxel of edge s is 2 px at 914·s:

| Level | 2 px at | Replaces |
|---|---|---|
| 2 m | 1.83 km | trees' 1-2 m voxel levels |
| 4 m | 3.66 km | trees' 4 m roots |
| 8 m | 7.3 km | - |

## Measured ceiling (premise step 1, lane bricks, 2026-12-02)

Bricks ran step 1 on main 2c7b1f0 plus a throwaway define in `cell_cull.comp`
(`TREE_MAX_DISTANCE`). Past D, the view skips a cell's trees and does not
append it as a far cell; the shadow passes are unchanged. The source is the
bricks report, `.superpowers/fable-review/reports/2026-12-02-bricks.md`,
Milestone 7. All runs are Release 2560x1440 DLSS, `--trees --visibility on`.

Captures (`--capture-views`, one launch per D):

| View | GPU at ∞ | at 3660 | at 1830 | at 900 |
|---|---|---|---|---|
| aerial-high | 38.27 | 12.91 | 12.91 | 13.06 |
| overview | 18.10 | 18.13 | 17.83 | 16.48 |
| o4 | 20.60 | 20.44 | 20.12 | 19.31 |
| s1 | 16.32 | 16.38 | 16.38 | 14.88 |

- **Aerial-high ceiling: 25.36 ms**, the same at every D. No tree in that view
  is nearer than 3.66 km. The ∞ − 1830 delta splits as:

  | Pass | ms |
  |---|---|
  | cull early | 0.49 |
  | traverse | 3.39 |
  | cull clusters | 5.94 |
  | voxel bricks | 11.40 |
  | voxel trees | 1.41 |
  | scene early | 1.33 |
  | cull late | 0.41 |
  | voxel bricks late | 0.33 |
  | scene late | 0.15 |
  | resolve | 0.70 |
  | bloom | 0.14 |
  | far field | 0.08 |
  | gi probes | −0.37 |

- **Route aerial segment at D = 1830: 21.72 → 15.78 ms (−5.94).** The 1% low
  goes 26.3 → 54.4 fps. The whole route improves by −0.86 ms (hops excluded),
  and no other segment moves by more than 0.6 ms. The route was not run at
  3660.
- **Ground views gain almost nothing.** At 3660 nothing is removed above the
  floor. At 1830 the removal is 0.27 (overview), 0.48 (o4) and 0 (s1). At
  900 it is 1.6 / 1.3 / 1.4, but 900 m is closer than any patch level in this
  page. Past 1.8 km the trees are already cheap from the ground. So patches
  pay above the forest (flight, aerial views), not on foot.
- **Look of the far trees simply gone** (`image-gates.py diff` against ∞; the
  floor is ∞ against ∞):

  | View | Floor | Trees gone past 3660 |
  |---|---|---|
  | aerial-high | 0.128 | 1.738 |
  | o4 | 0.396 | 0.797 at 1830 |

  Images are in
  `meridian-ceiling/.superpowers/night/fixed/ceiling/d-{inf,1830,3660,900}/`,
  side by side in `side-aerial-high-inf-vs-1830.png`. The canopy texture goes
  and the forest floor reads dark with speckle. That is what the patches must
  restore.
- **Sun shadows** are 0.00 ms in every run (still or cached cascades). The
  probe skips only the view, so the ceiling holds no shadow saving.

### What the critique changes in this page

Bricks raised eight points; each is handled here.

1. Every tree at aerial-high is past 3.66 km, not "nearly every". Confirmed
   by identical frames and 0 voxel trees at all three D.
2. The removable work is 25.4 ms, not the 21.9 ms this page summed. Scene
   early, resolve, the late passes and the far-cell boxes were missing.
   Patches pay part of those back per covered pixel (scene early, resolve),
   so they count as the stand-in's costs as well as savings.
3. The route's aerial ceiling is 5.94 ms at 1830. That distance is P0's
   switch (2 m voxel at 2 px), so it is the ceiling for P0 + P1. Without the
   P0 ring the ceiling is the 3660 one, which is near zero at ground views and
   unmeasured on the route. **So the P0 ring is not optional for the route.**
4. Ground views gain ≤ 0.5 ms at 1830. The motivation ("98% of trees past
   400 m") does not become ground-view time. This page now claims the gain
   for flight and aerial views only.
5. Per-cluster overhead, not voxels, is the far cost: milestone 6's
   small-cluster probe put clusters of ≤ 8 bricks at 8.7 of 11.4 ms. So about
   60x fewer clusters is the lever that matters. Ground views list about 25M
   voxels in 3.4 ms (about 0.14 ns per voxel), so the patches' ~3.2M voxels
   cost about 0.45 ms to list. The "2-3 ms if full lanes cost more" branch is
   pessimistic for listing, but scene early and resolve were missing from the
   table (see the revised table below).
6. Mirrored patches past the crop are new work. Today aerial-high draws 285
   far-cell boxes past the trees, and patch instances to 16 km add clusters
   that the ceiling does not count. The stand-in must include them.
7. Kill rule 2 ("stand-in costs more than a third of its ceiling") sets a
   budget of **8.5 ms at aerial-high and 2.0 ms on the route's aerial
   segment**.
8. The capture floor is 0.13-0.40/255, not CLAUDE.md's ~1e-6. The seam's
   image gate uses the measured floor (∞ against ∞ per view).

## Stand-in measured (premise step 2, lane bricks, 2026-12-02)

What was measured is not a patch. It is the far field's 4 m surface voxels
(top-only cut, 13.5M voxels, flat palette colour, no occlusion test) drawn
through the brick path past 1830 m, compared with the 1830 m control (trees
cut past 1830 m). The source is the bricks report Milestone 8 and the backlog
row "Forest patch proxies" on motion-perf 17d2052.

| View | Control (trees cut past 1830 m) | Stand-in added | Kill budget (1/3 of the ceiling) |
|---|---|---|---|
| aerial-high | 12.92 ms | +6.43 (bricks +2.25, voxel trees +2.68, resolve +1.70) | 8.5: within |
| climb | - | +6.18 | - |
| overview / o4 / s1 | - | +2.64 / +9.90 / +0.09 | - |
| route aerial segment | 15.73 ms | +2.46 (to 18.19) | 2.0: over by 0.46 |
| ground route segments | - | +8-12 | none: no HiZ test in the stand-in |

- **Cost.** At aerial-high the stand-in keeps 19 of the 25.4 ms. On the
  aerial segment it keeps 3.5 of 5.9 ms, missing the kill budget by 0.46 ms.
  The ground segments' +8-12 ms comes from drawing the stand-in without the
  occlusion test, which a real patch level gets from `cluster_cull` like any
  cluster. Until a patch runs with HiZ, those segments are unproven either
  way.
- **Look**, from the climb view: it fails.
  - Flat 4 m mats past 1830 m.
  - The 1830 m line is visible in every frame and sweeps over the ground as
    the camera climbs.
  - A dark region. Bricks' guess, not checked: the real trees still cast into
    the sun cascades.
  - Aerial-high still reads as forest.
- **Frames:**
  `meridian-ceiling/.superpowers/night/fixed/ceiling/side2-climb-main-vs-standin.png`,
  `side2-aerial-high-main-vs-standin.png`, `seam-climb-036.png`.
- **What the stand-in leaves out of the design:**
  - The P0 2 m ring at the switch, which is where the visible line is.
  - The trees' own voxel material (coverage-weighted albedo, transmission,
    lobe) in place of a flat palette.
  - Occlusion culling.
  - Matching shadows: the cascades still cast the real trees.
- **Bricks' estimate to build:** 12-14 lane days, or about 9 without the 2 m
  ring and horizon mirroring.
- **Cheapest next test, if built (one day):** a 2 m ring at the switch plus a
  luminance match, then the climb pair again.

**Status: the user decides with the frames.** The aerial gain is real (the
25.4 ms ceiling, of which a crude stand-in keeps 6.4 ms). The seam is the
open risk, and the route segment is 0.46 ms over the kill budget before
occlusion.

## Expected counts and ms (estimates, revised with the ceiling)

Assumptions, none measured:

- A full-forest 64 m patch at 4 m has 16 × 16 columns, about 70% canopy, and
  about 1.5 surface voxels per column after the cut. That is about 270 voxels,
  or about 5 clusters of about 54 voxels.
- The average crop cell holds 2.74M forest trees over about 48k cells, so
  about 57 trees. At aerial-high's 5.4 clusters and 12.2 voxels per tree, that
  is about 310 clusters and about 700 voxels.
- So a patch has about 60x fewer clusters and about 2.5x fewer voxels.

Aerial-high is the route's 4.3 km-high end view, so nearly every tree is past
3.66 km (an inference from the camera). If all 676k drawn trees become
patches, that is about 12k patches, about 60k clusters and about 3.2M voxels.

| Cost | How it is estimated | Patches |
|---|---|---|
| cull + traverse | 9.45 ms / 3.64M clusters = 2.6 ns per cluster | ~0.16 ms |
| listing | about 3.1 ns per 64-lane workgroup (11.44 ms / 3.64M); patch clusters fill the lanes | ~0.2 ms |
| quads | 1.00 ms / 8.24M voxels | ~0.4 ms |
| instance cull | most of 0.50 ms goes, since instances are not read | small |
| listing, revised | 0.14 ns per voxel at ground views (critique 5) | ~0.45 ms |
| scene early + resolve | the quads' raster and shading per covered pixel; at most what the trees paid (1.33 + 0.70) | ≤ 2.0 ms |
| mirrored patches to 16 km | not counted by the ceiling (critique 6) | unknown, stand-in measures it |
| **Total** | | **~1.5-3 ms against the 25.4 ms ceiling; kill budget 8.5 ms** |

The measured removable work is 25.4 ms (see the ceiling above), not the
21.9 ms first summed here.

On the route's aerial segment the measured ceiling at 1830 m is 5.94 ms.
With patches costing a share of it, the expected saving is about 4-5 ms,
and the kill budget is 2.0 ms. This needs the P0 ring (critique 3).

## Memory and build time (estimates)

About 230 MB resident for the 4, 8 and 16 m levels over the crop, plus about
100 MB for a 2 m ring. Mirrored cells cost 0 MB. The frozen tier's 4 m level
alone was 895 MiB, because it stored whole volumes, not surfaces. The
breakdown by level and the build are in "Build at load" below. Build time is
not measured.

## The seam

- **Same voxel size on both sides.** The 4 m patch replaces trees that already
  draw their 4 m root voxels at that distance. The visible change is grid
  alignment (tree-local, rotated → world) and merged overlap, not resolution.
- **Same material.** Patch voxels take coverage-weighted albedo from the trees'
  own voxels, so mean luminance matches by construction.
  - Gate: region luminance across the switch, patch on/off, within the
    capture floor.
  - Gate: in-motion jitter (`tools/motion-clarity.sh`) on a fly through the
    switch distance.
- **Dither band only if the pop shows.** Fallback: a ±10% distance band where
  the listing's coverage hash keeps a hash-chosen part of each side, which
  DLSS integrates. It costs both sides' clusters inside the band.

## Shadows and GI

- **Cascades.** Cascades 0-3 reach 1.28 km. Patches start at 1.83 km at the
  earliest, so the cascades that cast voxel clusters are unchanged.
- **Cascade 4 (5.12 km).** It casts marched far cells today. It could cast
  patch clusters instead: cheaper and consistent with what is seen. Leave that
  for a later step.
- **Far shadow map.** Past 4 km receivers read the far shadow map built from
  the far-field bricks. Unchanged.
- **GI.** The probes march the far-field bricks, the same splat that the
  patches come from, so the GI and the drawn far forest describe the same
  trees. Unchanged.

## Build at load (detail for a plan)

The existing pieces this builds from, as read on main 2c7b1f0:

- **Far-field splat** (farfield.h, `farfield_splat.comp`). Per 64 m cell and
  level (4/8/16 m) it holds sparse brick columns (`BrickColumn`, 8 B: first
  brick, base height, count). Each brick is a `BrickHeader` (12 B: 64-bit
  occupancy, first voxel) plus a compact pool of 4 B voxels (extinction code,
  octahedral normal 2 x u8, albedo palette index). Each cell also has a
  `FarCell` (16 B: bottom, top, treeCount, treeHeight).
- **Tree voxel clusters** (voxelize.h, gpu_types.h). Each is a `ClusterInfo`
  (80 B) with `voxelEdge > 0`. Its bricks are `VoxelBrickRef` (24 B: lattice
  origin, first voxel, 64-bit occupancy) in the voxel brick pool, and each
  voxel is a `PackedVoxel` (16 B: optical depth x/y/z plus lobe alignment,
  sqrt albedo plus roughness, transmission, octahedral normal 2 x 16 bits).
  Clusters hang off `ClusterNodeInfo` BVH nodes (48 B) per DAG level.

### Data per 64 m cell

A patch is a mesh-like entry, one per crop cell that holds trees:

| Level | Voxel edge | Bricks (4^3, edge) | Columns per cell | Source |
|---|---|---|---|---|
| P0 | 2 m | 8 m | 8 x 8 | new 2 m splat level, from the same 1 m templates |
| P1 | 4 m | 16 m | 4 x 4 | far-field L0 |
| P2 | 8 m | 32 m | 2 x 2 | far-field L1 |
| P3 | 16 m | 64 m | 1 | far-field L2 (the patch's root) |

- Per level: kept bricks as `VoxelBrickRef` and voxels as `PackedVoxel`,
  appended to the existing voxel brick pool, plus one `ClusterInfo` per group
  of bricks (at most 64 present voxels, the `voxel_bricks.comp` workgroup).
  There is one BVH node per cell and level.
- Patch clusters set `mesh` to a patch mesh id range. `firstVertex` is the
  coverage seed, hashed from the cell coordinates.
- A patch instance is 24 B (the `PlacedInstance` shape): the cell origin, no
  rotation, scale 1, and a mirror flag in place of the rotation for cells past
  the crop.

### From the splat's 4 B voxel to the brick path's 16 B voxel

- **Optical depth.** Extinction × edge, equal on all three axes. The splat
  stores one extinction per voxel. A tree voxel's per-axis depths come from
  `bruteForceOpticalDepth`-like rays, which are not available here.
- **Albedo and transmission.** From the palette slot's mean albedo and the
  prototype's mean transmission. Both are per mesh slot (`kFarSlots` 8) and
  are computed once from the template voxels.
- **Normal and alignment.** The splat's octahedral normal, with a low
  alignment (wide lobe), as for the trees' coarse levels.

### Surface cut

A voxel is kept when its optical depth from above, accumulated down its
column, is under about 4 (opaque at the 2% level). Voxels the camera cannot
see from any direction above the horizon are dropped. *Estimate:* about 1.5
voxels per column, as in the counts above.

### Selection

This replaces the far-cell box draw in the view.

- `cell_cull`'s `farSwitch` now emits a patch instance at the cell's level
  instead of appending the far cell. The level is the coarsest whose voxel is
  at most `kVoxelPixels` (2 px).
- Past the switch, the trees are skipped as today. P0 starts where a 2 m
  voxel is 2 px, which is 1.83 km.
- The parent-error rule: P_k's error is its voxel edge, and the trees' parent
  error is P0's. So a cell is either trees or a patch, never both. This is
  the rule Nanite Assemblies write back as `ParentLODError`.
- Cells outside the crop are mirrored (MIRRORED_REPEAT) and use the mirror
  cell's patch with the flag. `voxel_instance.mesh` flips the stored normal's
  x or z, and quads face the camera, so nothing else changes.

### Memory by level (estimate)

Each voxel is a 16 B `PackedVoxel`, plus 24 B per brick, plus 80 B per
cluster. There are about 34k crop forest cells.

| Level | Voxels per full cell (est.) | Bytes per cell (est.) | Crop total |
|---|---|---|---|
| P0 2 m | ~1,100 | ~19 KB | ~650 MB (whole crop: no). Ring 1.8-3.7 km: ~5.4k cells, ~100 MB |
| P1 4 m | ~270 | ~5 KB | ~170 MB |
| P2 8 m | ~70 | ~1.3 KB | ~45 MB |
| P3 16 m | ~20 | ~0.4 KB | ~14 MB |

Resident without P0 is about 230 MB. With the P0 ring it is about 330 MB.
Mirrored cells cost 0 MB. For comparison, the far field's own splat is
394 MiB resident (decisions.md M2a) and stays for GI and the far shadow map.

### Streaming

- P1-P3 are built once at `setPlacement`, for the whole crop, beside the
  splat. *Estimate:* a GPU pass per level over the splat's bricks, well under
  a second.
- P0 lives in a ring of cells around the camera, between the 2 m and 4 m
  switch distances, rebuilt from the 1 m templates as cells enter it. It uses
  the far-field splat's own compute shape (instances of the cell → template
  voxels → bricks) on a budget of N cells per frame, the way the grass ring
  streams. Until a cell's P0 is built, that cell stays as trees.

### What the cascades and GI read

- **Cascades 0-3.** They end at 1.28 km, before any patch, so they are
  unchanged.
- **Cascade 4.** Today it casts far cells marched along the sun. A later step
  can cast P2/P3 patch clusters through `voxel_bricks` instead, the same path
  as cascades 0-3, so that what is seen and what casts agree.
- **Far shadow map.** Unchanged.
- **GI probes.** They keep marching the splat (`farFieldTransmittanceScatter`),
  which is the same source as the patches. The probes and the drawn far
  forest therefore describe the same trees, which they do not today (the
  drawn trees are the instances' own voxel levels).

## Premise test (one GPU hour, one control each)

The premise has two parts: (1) the trees past the switch cost what aerial-high
suggests, and (2) patches of that area cost a fraction of it.

Step 1 has run (lane bricks; results in "Measured ceiling" above). Both gates
pass: 25.36 ms at aerial-high (≥ 3) and 5.94 ms on the aerial segment
(≥ 1), so step 2 goes ahead. The original text follows.

1. **Ceiling.** Add a temporary flag `--tree-max-distance D`, not committed:
   `cell_cull` skips placed-tree cells whose nearest point is past D.
   - Run one `--capture-views` launch per D over aerial-high, a1, overview and
     the route's aerial end view, with `--trees --visibility on`.
   - D takes the values ∞, 3660 and 1830.
   - The ms removed is the most patches can save.
   - **Control:** D = ∞ must equal main within the capture floor in image and
     per-pass ms (a second launch at ∞ gives the floor).
2. **Patch cost stand-in.** Same flag, plus a temporary path that lists, for
   each skipped cell, its far-field 4 m voxels with an empty neighbour above as
   one voxel cluster per brick into the existing `voxel_bricks` /
   `voxel_instance.mesh` path. This uses flat palette colour and no new build.
   - Measure the four views again: listing, quad and resolve ms of the stand-in.
   - **Control:** the stand-in with zero cells listed must match run 1's D
     figures.
3. **Kill or keep.**
   - **Kill** if the aerial-high ceiling at D = 3660 is under 3 ms.
   - **Kill** if the stand-in costs more than a third of its ceiling: 8.5 ms
     at aerial-high, 2.0 ms on the route's aerial segment, including the
     mirrored patches to 16 km.
   - **Keep** otherwise. The build, the 2 m ring and the seam work then follow
     as a plan.

Run 1 is 7 launches. Run 2 is about 2 more plus a small shader change.
Together they fit one GPU hour on tonight's queue.

## Not checked

- Every patch-side estimate: voxel and cluster counts, ms, memory and build
  time. Only the ceiling (what removing the trees saves) is measured.
- The route at D = 3660, which is the ceiling without the P0 ring.
- The cost of mirrored patch instances past the crop.
- The ceiling probe's D = ∞ against main itself (its control was ∞ against ∞
  on the probe build).
- Why gi probes rise 0.37 ms at aerial-high without trees.
- Unreal's runtime selection of assembly levels (only the build side was read).
- The look at the switch: no image exists yet.
