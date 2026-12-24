# The engine's structure (2026-12-24)

Status: **stages 1 to 3 in, as far as they need no choice of the owner's** ("Where things stand"). The owner accepted the direction on 2026-12-24: a real engine structure, an ECS,
physics, trees, water and weather as parts of one shared world, and a picture that gets significantly better.

This page is what we build from. The evidence, 19 decisions and the budgets are in the research report,
`meridian-research/reports/Meridian world layer and ECS plan.md`; what a second round of research and tonight's
measurements changed is already worked in here and listed at the end. Where the two disagree, this page wins.

## The idea in five lines
1. **The world is not the renderer.** One description of the land and what stands on it; the renderer, physics, weather
   and sound read it. None of them owns it.
2. **Every solid thing has one record and one permanent key.** Small plants stay a rule, worked out where they are looked at.
3. **The ECS holds only what moves or has changed:** hundreds to thousands of things, never the millions of plants.
4. **Slow things are cooked:** worked out once, kept on disk under the hash of all they were made from.
5. **One traced scene** for eye, sun and light, updated by changes.

## Five kinds of data
| Kind | Like | For | How many |
|---|---|---|---|
| Entity | a row in a live table | the walker, pushed stones, felled trees, wind sources | up to thousands |
| Record | a row in a read-only table, by place | large stones, trees, bushes at rest | tens of thousands loaded |
| Rule | a computed column | grass, grit, litter | no limit |
| Field | a raster | height, wetness, snow, flow, wind | fixed size |
| Service | a program with its own insides | renderer, physics, weather clock, sound | one each |

A stone at rest is a record. Near something that moves it gets a collision body for as long as that lasts. Pushed, it
becomes an entity and its record is marked hidden, never deleted. Rain on it is a field, not a change of the stone.

## Modules
`meridian_core` (log, files, cook store) uses nothing of the engine's. `land`, `cells` and `world` follow as libraries that
don't link Vulkan, so the build itself forbids a step in the wrong direction. The renderer never learns what an entity
is, and nothing but the renderer learns what Vulkan is. Engine code names no plant, rock or place.

    files ─► cook ─► cells ─► land ─► world (ECS) ◄─► physics
                                │        │  weather ─┘
                                └────────┴─► one hand-over a frame ─► renderer

**Dividing the renderer.** Taking the world out isn't enough: it is one struct of 1,139 lines, and one function of 1,518.
Each feature gets an owner with its own pipelines, buffers and settings, and the same few functions: create, resize,
forget (its history), record, memory, destroy. No plugin system, no graph, no virtual functions. One at a time, when a stage
touches it. Every stage says which owner left the struct, and the two numbers may only fall.

## Rules that are cheap now and dear later
- **Keys**: layer number, square x, square y; random for what is placed by hand. Never the cell, never the place in a list.
  The save keeps which layer number means which kind.
- **Names**: each kind of plant, stone or surface has one file with a permanent readable name (`plant.bilberry`), what it is
  made of, how it answers to rain, snow and season, and where it came from with its licence. Place files only say where it goes.
- **Trouble** (`core/log.h`): expected, return a value; bad data, throw with file and place; a bug, `MERIDIAN_ASSERT`, on in
  release builds too. A crash leaves a record.
- **Clocks**: *real* (camera, tools), *world* (physics, wind; can pause), *calendar* (sun, drying, snow). Each system says which.
- **Moving things** keep two simulated poses and are drawn between them: at 90 frames and 60 steps a second every third
  frame has no step of its own.
- **Events** between systems: one list a frame of plain records, sorted by key. No callbacks.
- **Components**: one description each, read by save, undo and inspector alike.
- **Whether a thing exists** is decided once, on the CPU, by the cook. Where exactly it leans may differ by a millimetre.
- **Errors in the order of calls** must not be possible: one call hands the renderer a whole scene.

## Stages
Each ends in something to look at. A step that only moves code must leave the traced scene the same to the last bit
(`tools/scene-check.sh`) and lead straight into one that shows. For speed: no slower than before, plus the stage's own line.

| Stage | Built | Seen at its end |
|---|---|---|
| 1 | The scene check. Log, errors, crash record. Paths that work on another machine. The cook store. What isn't read isn't loaded. Tests: rough trees in the frame, libraries | Starts at once, fewer hitches; no better picture yet |
| 2a | `land` leaves the renderer; one call for the scene | nothing: the same to the last bit |
| 2b | Kind and place files. Cells of 256 m. Solid stones decided by the cook, records and keys | stones as they lie today, but known |
| 2c | Physics, a walker | stones stop you, ledges carry you |
| 2d | *If it looks better:* stones settled by physics when cooked | scree that lies as it fell |
| 3 | The ECS in full, moving instances with their last pose, events, saves, a small editor | stones roll and stay where they come to rest |
| 4 | Trees as records, four levels of detail, shared twigs; the raster renderer goes, if the owner agrees | forest |
| 5a | Particles: a buffer on the GPU, drawn over the traced picture into the denoiser's own layer | rain, dust, spray |
| 5b | Ground that remembers the weather | wet, puddled, drying ground |
| 6 | Merged patches of meadow with the tuft's mean light | taller, denser, calmer grass |
| 7 | Water as a field | streams and lakes |

## What changed since the report
- **Stage 2 was too much at once** (nine of nineteen decisions): four gates now, the last one optional.
- **Solid stones are not stored.** What stands in a 256 m cell is worked out in about 35 ms on one thread, and 2 to 4
  microseconds more for how each stands: a worker does that when the cell comes near. Only what was moved or taken away will be
  written down (stage 3), by layer and square. Until then the graphics card still decides for itself what it draws, by the
  same rule; when things can be moved it has to be told.
- **The fine ground for physics is a mesh, not a height field**, against the trial's advice: our ground has ledges that stand
  out. Where it is plain its net is 648 triangles for 8 m.
- **Jolt needs what its defaults lack**: moving stones and trunks swept, two sub-steps while a tree falls. To be set by the
  kind of thing when things begin to move (stage 3).
- **Two grounds for physics**: as fine as it is seen for whoever walks, and with as few triangles as keep it true to 2 cm for
  what moves. On the fine one a moving block cost 40 microseconds a step.
- **The ground always wins**: a small slab under a heavy block is pressed through it, whatever the solver's settings; its
  middle is kept over the surface (`liftSunk()`).
- **Settling a cell's stones takes 7 to 17 s** and is the same alone and in a full cook only if strips along the borders are
  settled first. Stage 2d, cooked, never in the game.
- **Settled stones and "a cell cooked alone is the same to the byte" contradict each other**: a stone rests on its neighbour,
  across the cell's edge. Existence keeps the rule; poses don't, until a trial shows a way.
- **Particles were hidden in the weather stage**, and assets, materials and textures were missing altogether.
- **The even camera step is dropped.** Replayed on the recorded runs, on a screen with a fixed 240 Hz: 2.04 to 1.98 ms of
  unevenness in the meadow, 2.09 to 2.03 at the cliff. The screen's own steps are most of it. Worth another look with
  variable refresh, where the same change gives 0.72 to 0.59 and 0.71 to 0.52.
- **Not all speed is in the traced scene.** Ranked experiments: `meridian-research/research_notes/Engine gaps and library
  trials/denoiser_and_frame_time.md`, section 6. Together a likely 0.8 to 1.6 ms; the full world still needs more than that,
  or DLSS Balanced.
- **Without an NVIDIA card** the way is NVIDIA's own older denoiser (NRD) with FSR 3.1 behind it. It needs the light split into
  matte and shiny before the surface's colour goes in. Not faster than what we have; a fallback.

## Where things stand
Kept up to date with every step.

| Step | State | Proof |
|---|---|---|
| Scene check, log, errors, crash record, cook store, relocatable paths | in | two runs of one build are the same to the last bit; 0.1 % less reach shows |
| Load only what is read; memory by owner (command `memory`) | in | 3,040 to 1,883 MiB before the land, scene the same |
| Speed: the four savings of 24 December | in | 90 to 94 and 90 to 96 fps, one run each |
| Rough trees | measured, not in | open forest 0.6 ms, closed 1.8 ms moving (`rough_trees.md` in the research notes) |
| 2a: the land is its own (`terrain/land.h`, library `meridian_land`, no Vulkan); one call `setLand` | in | scene and first surface the same to the last bit; one copy of the heights, not three |
| 2b, first part: places, kinds and rocks as text in the repository (`content/`, `terrain/place.h`), `--place`, permanent layer numbers | in | scene the same to the last bit; with the list shuffled and a new kind in its middle, all 270,000 things in four views stand as before |
| 2b, second part: the processor knows what stands where and how (`terrain/stands.h`), without a renderer | in | thing by thing against the traced scene (`meridian-cook --check-stands`): all solid stones there, 0.0 to 0.13 mm off in the middle, 8.5 mm at most; of all else one river cobble in four views differs |
| 2c, the part no library decides: the ground to stand on and its solid stones, in pieces of 8 m (`terrain/solid_ground.h`) | in | 7 to 15 ms a piece on one thread, 44 at most; within 2 cm of the finest ground in 99 of 100 places, 6 cm between broken rock (`ground_for_physics.md` in the research notes) |
| 3, second part: what moves is drawn, with where it was a frame ago (`renderer_loose.cpp`); `E` or `push` in the game | in | with nothing moved the scene is the same to the last bit; the moment a stone comes loose can't be seen, no trail behind it (film `push-a`). 455 stones loose at once: 0.3 to 0.9 ms a frame on the main thread, 2.4 at most, and none falls through |
| 3, third part: plants lean away from feet and stones and rise again (`land_press.comp`) | in, a first version | seen on film `trail-on` against `trail-off`: faint, whole tufts tip instead of being flattened; for the owner to judge |
| Libraries, by trial (`library_trials.md` in the research notes) | decided, the owner may object | **ECS: our own store**: 0.24 ms a frame against EnTT's 0.36, 0.3 s to compile a file against 3.2; EnTT stays as the partner it is tested against. **Physics: Jolt**, narrowly: Box3D is better at falling trunks, but has no finished walker and calls itself alpha |
| 2c: physics (`physics/physics.h`, Jolt known to `physics.cpp` alone) and one who walks (`physics/walk.h`, `F` in the game) | in | 48 walkers, 1.65 km through meadow, cliff foot, ledges, river and scree: none fell through, none stuck; 5 to 24 microseconds a frame in the middle, 0.9 ms at most. In the game walking costs nothing that shows: runs differ by 0.3 ms among themselves, whether somebody walks or not |
| 3, first part: the ECS (`world/store.h`), permanent keys (`world/key.h`), stones that wake, roll, strike others and rest (`world/world.h`) | in | the store against a plain list through 200,000 random changes; 0.259 ms in the trial's frame with its checks always on (EnTT 0.36); a woken stone lies where the land had it, to 1 mm; the same pushes twice give the same world to the last bit |
| Denoiser's preset E, DLSS Balanced | measured, the owner's choice | E: grass standing in the wind flickers 0.20 instead of 0.44 (twice each), 0.17 ms dearer; it is 9 % softer and keeps 70 % of slow movement. Balanced: 8.4 to 9.4 ms instead of 10.5 to 11.8 on the meadow route, one run |

**Not in yet, of the stages counted as in** (24 December, noon)
- Stage 1: a limit on what new land may cost a frame, so the slowest 1 % is 68 to 85 fps where the plan wants 78; timers for the
  parts of the light's cost.
- Stage 2: the graphics card still decides for itself which solid stones stand, by the same rule, instead of being told. Cells
  of 256 m aren't there: nothing needed them yet, trees will. 2d, settled stones, waits for the owner's eye.
- Stage 3: saves, a small editor, the list of events. What has been moved is forgotten when the program ends.
- Stages 4 to 7 haven't begun: trees, particles, ground that remembers the weather, the denser meadow, water.

| The renderer's two numbers, which may only fall | before | now |
|---|---|---|
| Struct `Renderer::Impl`, lines | 1,139 | 1,123 |
| `Renderer::draw`, lines | 1,518 | 1,515 |

Owners that have left the struct: what stands on the land and what has left it (`land_stands.h`), the memory book, the scene dump, the raster path's lists (`raster_lists.h`: what is only the
raster path's gathers there), the land's data.
