# Forest patch proxies: plan

Status: in progress (stage 1 thinned and under review on branch night-far, 2026-12-03; stages 2-3 not started)

Spec: `docs/superpowers/specs/2026-12-02-forest-patch-proxies-design.md`
(decided). Every stage ends in something that runs behind
`--forest-patches on`, default off.

## Stage 1: one 4 m level per crop cell, hard switch at 3.66 km

1. **CPU bake** (`engine/include/meridian/forest_patch.h`,
   `engine/src/forest_patch.cpp`, `tests/forest_patch_test.cpp`): 4 m
   templates from the 1 m far voxels; per cell, the trees' deposits into the
   world lattice (with a one-voxel halo from trees in neighbouring cells),
   axis depths, the hidden drop, bricks, clusters of at most 64 voxels.
   Verify: unit tests (one tree conserves coverage-weighted albedo and
   projected coverage; a quarter turn swaps x and z depths; a border tree
   lands in both cells; an interior voxel of a solid block is dropped).
2. **Renderer** (`renderer_farfield.cpp`): `Renderer::setForestPatches`
   before `setPlacement`; in `buildFarField`, read the placed table back,
   bake, upload the patch mesh and a per-cell (first cluster, count) table;
   `GpuFarField.patches`. Prints cells, clusters, bricks, voxels, MiB, ms.
   Verify: Release build; startup line; VRAM delta from `Loaded: resident`.
3. **Shaders**: `cell_cull.comp` emits the patch work items past the patch
   switch; `loadInstance` gives `kPatchInstance` the identity;
   `cluster_cull.comp` lets the patch draw wherever voxel LOD is on.
   Verify: Debug capture, 20 frames, 0 validation errors.
4. **Game and docs**: `--forest-patches on|off`, `cli.md`, `architecture.md`
   frame order, `decisions.md` entry, backlog row.
5. **Proof (2 launches)**: high aerial view on/off (GPU ms and the picture
   side by side); a fly-in across 3.66 km for the seam. Plus the user's
   start-view pair.

Per-frame cost of a patched cell, against a cell of trees: one `cell_cull`
thread (the box test it already runs), one or more work items (no instance
cull, no BVH traversal), and `cluster_cull` / `voxel_bricks` per patch
cluster (about 5 per cell, estimate) against about 310 per cell of trees.

## Stage 2: the 2 m ring at 1.83 km (next, not an afterthought)

The route's aerial ceiling is 5.9 ms at 1.83 km (spec, "Measured
ceiling"); stage 1 leaves it on the table. A 2 m level for the whole crop is
about 650 MB (estimate), so the 2 m patches live in a ring of cells between
1.83 and 3.66 km around the camera, baked as cells enter it (a budget of
cells per frame, the grass ring's shape; a worker thread or the GPU splat's
compute shape), the trees kept until a cell's patch is ready. The 4 m level
stays for the whole crop. Then the seam check at 1.83 km.

## Stage 3: coarser levels and the horizon

8 and 16 m levels (a patch DAG per cell, the parent-error rule), which may
replace the far cells' marched boxes; mirrored patches past the crop; cascade
4 casting patch clusters.
