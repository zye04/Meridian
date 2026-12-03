# State

Where the project stands and what comes next. Keep it short and current;
replace what is no longer true instead of appending.

## How we work

Since 2026-12-03 the user writes the code and is learning the engine; Claude
is the pair (see `CLAUDE.md`, "How we work"). Before that the engine was
built in fifteen days by parallel agent sessions: it works and is tested, but
it carries many alternative code paths behind flags, and nobody but the
agents had read it.

## What runs

`./play.sh` launches the game as it is played: the 4 x 4 km relief patch,
trees on, the "clearings" look. One flag per line; `docs/reference/cli.md`
says what each does. About 11 ms per frame at the start view, 12-13 ms in
the forest, 6.9 GiB of video memory, at 2560x1440 on the RTX 4080.

## Layout

    play.sh        launch the game
    engine/        the engine (static library), one folder per topic, the same names under
                   include/meridian/ (headers), src/ (C++) and shaders/:
                   core, geometry, cluster_lod, voxels, far_forest, terrain, placement,
                   lighting, sky, post, reference, debug, renderer
                   (what each holds: docs/reference/architecture.md, "Layout")
    game/          the game built on it: main.cpp (flags, the loop), overlays
    tests/         unit tests (ctest)
    tools/         asset pipeline (cook/, unreal/, usd2gltf/, fetch-*.sh) and image/benchmark checks
    docs/          this file, engine-map.md, backlog.md, assets.md, reference/, history/
    assets/        models, textures, terrain (git-ignored, 103 GB)
    build/         Debug build (slow, catches memory bugs); build-release/ is what play.sh runs

## Learning path

Six ideas, each tied to something seen while playing. One short session
each; the user explains it back and makes one small change himself. Notes
go into `docs/engine-map.md`.

1. What a frame is: geometry in, pixels out. *Not started.*
2. How a surface gets its brightness: sun, sky, bounce. (The black shade.)
3. Shadows. (Black tree shadows, missing small shadows.)
4. Exposure and tone. (The dark forest interior; `exposure-shade`.)
5. Detail at scale: LOD, clusters, voxels. (Tree pop, where the grass ends.)
6. Time: how frames blend. (Smear, jitter, shimmer.)

First exercise set, not yet done: read the first hundred lines of
`game/src/main.cpp` and name one line that makes sense, one that is noise,
one surprise.

## Cleanup

- Stage 1, done 2026-12-03: one folder, one branch. Unfinished work is kept
  as `archive/*` tags on origin.
- Stage 2, done 2026-12-03: dead docs and tools removed; the state before it
  is the tag `archive/before-cleanup-2026-12-03`.
- Stage 3, not started: make what `play.sh` runs the engine's only path.
  Each flag in it becomes the default and the alternatives are deleted with
  their code, one at a time, each checked by a pixel-identical capture.
  62 flags and 23 effects today. The user sees the list of what goes before
  anything is cut; some tools stay on purpose (the reference path tracer).
- Then: split the files that do several jobs (`game/src/main.cpp` 2,580
  lines, `engine/src/renderer/renderer_frame.cpp` 2,300).

## Open, in the user's words

- Grass: no frame may show where the blades end. Three approaches tried;
  the last (`archive/day-ground-table`) matches hue and, at eye height,
  contrast from 13 m, but the real blades are 0.41-0.81x as bright as the
  prefiltered ground from 9 m. Cause not split (sun or sky part).
- Forest interior "doesn't look natural at all": `exposure-shade` opens the
  exposure; the bare forest floor and leaf energy remain.
- Near view: blurry bark up close, flat leaves, a grey-blue haze on sunlit
  leaves, backlit leaves as dark slabs.
- Clouds: smooth tops; less cover than the reference.
- Tree pop when flying toward trees.

`docs/backlog.md` has the full list with measurements.

## Known small defects

- `--effects exposure-shade` accepts a negative value (should be rejected).
- The in-game G panel does not know `exposure-shade` and may reset it.
- `cloud-sun-march` was not looked at with a low sun; `cloud-forward-diffuse`
  can over-brighten thin cloud edges (leave it off).
