# Forest patch proxies (far forest drawn per patch, not per tree)

Status: draft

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

## Expected counts and ms (estimates)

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
| **Total** | | **~1 ms, 2-3 ms if the per-workgroup cost rises with full lanes** |

Today the same work costs about 21.9 ms (9.45 + 11.44 + 1.00).

On the route's aerial segment (21.84 ms, voxel bricks 4.87 ms, rising from
1.4 to 4.3 km), patches would take the trees past 1.8-3.7 km. The expected
saving is about 3-5 ms of that segment. This estimate is the weakest: it
needs the premise test's split by distance.

## Memory and build time (estimates)

- **Crop forest cells.** About 34k (70% of about 48k).
- **Per voxel.** About 16 B of payload (albedo, coverage, normal), plus a
  24 B `VoxelBrickRef` per brick.

| Level | Memory |
|---|---|
| 4 m | 34k × 270 × 16 B ≈ 150 MB |
| 8 m | ~40 MB |
| 2 m | ~600 MB: too much for the whole crop. Build it only in a ring, or start at 4 m |

- **Mirrored cells.** 0 MB.
- **Starting point.** 4 m and 8 m only, about 190 MB.
- **Comparison.** The frozen tier's 4 m level alone was 895 MiB, because it
  stored whole volumes, not surfaces.
- **Build time.** Not measured. It is one GPU pass over the existing splat
  (surface test plus compaction) at `setPlacement`. *Estimate:* well under a
  second, beside the far field's own build.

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

## Premise test (one GPU hour, one control each)

The premise has two parts: (1) the trees past the switch cost what aerial-high
suggests, and (2) patches of that area cost a fraction of it.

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
   - **Kill** if the stand-in costs more than a third of its ceiling.
   - **Keep** otherwise. The build, the 2 m ring and the seam work then follow
     as a plan.

Run 1 is 7 launches. Run 2 is about 2 more plus a small shader change.
Together they fit one GPU hour on tonight's queue.

## Not checked

- Every estimate above: patch voxel and cluster counts, ms, memory, build
  time, and the route segment's saving.
- That aerial-high has almost no tree nearer than 3.66 km (inferred from the
  camera height).
- The per-voxel record size (taken as 16 B; not read from the voxel cluster
  layout).
- Unreal's runtime selection of assembly levels (only the build side was read).
- The look at the switch: no image exists yet.
