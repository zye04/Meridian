# Meridian: game CLI, controls and views

Reference for the game binary: every flag, the overlays, capture and
benchmark modes, and the named views. Read the part you need; CLAUDE.md
keeps the build/test/capture essentials. Every game run goes through
`flock /tmp/meridian-gpu.lock` (examples omit it).

## Controls, overlays, benchmark

`--place NAME|FILE.json` opens a place of `content/places` (`content/README.md`), path traced, at the camera it starts
with; `./play-valley.sh` plays it. The flags about the older terrain, its trees and its ground cover don't touch it.
`MERIDIAN_CONTENT`, `MERIDIAN_ASSETS` and `MERIDIAN_SHADERS` say where those folders are, if not beside the program or
where it was built. The log is kept in `~/.local/state/meridian/log.txt`, the one before as `log-before.txt`, and a
`crash-*.txt` there says where the program went down.

Controls: WASD, mouse, Esc; in the editor program, `F1` switches between the editor and the game (below). Fly mode: Space/Ctrl up/down, 30 m/s,
Shift x5. `F` toggles walk mode: eye 1.7 m above the ground, WASD horizontal at 1.4 m/s (Shift 5 m/s), Space jumps half a metre.
In a place (`--place`) one walks on the ground as it is: ledges carry, stones and what is over 0.4 m high stop, slopes over 50 degrees
can't be climbed. `E` (or the command `push KG_M/S`) pushes the stone in the middle of the picture: it rolls, strikes others and
stays where it comes to rest. `--run-at SECONDS COMMAND` runs a command so long into a scripted run. `--on-foot on` has a `--route` walked so.
Runs are fullscreen on the primary monitor at its mode's size by default; `--windowed`
opens a 1280x720 window instead (the compositor may resize it, so its size varies).
`G` opens the grading panel (Dear ImGui overlay): every `Grade` field,
sun azimuth/elevation, haze, bloom (intensity, scatter) and an Effects
section (`Effects`, renderer.h, `Renderer::setEffects`: parallax on/off + depth x0..4,
parallax self-shadow, terrain detail on/off (the 0.3 m noise on the two finest levels; off by default since the relief test), micro shadows on/off + strength (also darkens plant bases: architecture.md "Plant micro occlusion"), contact shadows on/off
(off skips the dispatch) + length x0..3, bloom on/off, cloud outline strength 0..3, cloud footprint on/off, cloud base light 0..2, cirrus breakup 0..1 (view march only), cut-out mip bias -2..2, stable TAA on/off), with Save, Load, Reset and a "show built-in
grade" A/B box. It frees the cursor and freezes the camera while open;
changes apply at once. Save writes the grade file,
`$XDG_CONFIG_HOME/meridian/grade.json` (default
`~/.config/meridian/grade.json`, shared by every checkout; flat JSON, field
names as in `grade.h` plus `sunAzimuthDegrees`, `sunElevationDegrees`,
`haze`, `fovDegrees`, `bloomIntensity`, `bloomScatter`, `effect*` keys; missing keys keep the built-in grade and look), which **interactive runs load at
startup** (explicit `--sun`, `--haze` and `--bloom` still win); capture runs ignore it so gates stay deterministic.
`--grade FILE` loads a grade file in any run (A/B captures of a tuned
look). The built-in grade (`kStartingGrade`, meridian_game.cpp;
history/designs/2026-12-22-sky-from-physics.md) is a camera's curve, straight to
0.65 of white, slope 1.008, offset -0.008, saturation 1.2, blues -10 deg;
the previous look is `--haze summer --grade tools/grades/starting-2026-11-28.json`
(both flags: the grade file carries no haze; 6504 K, EV 0, no offset,
greens -10 deg x1.5) for A/B. A grade file's `highlightChroma` (0..1, default 0 = AgX as is; G panel
"highlight chroma") brings display chroma back toward the graded colour's
own saturation where AgX's shoulder takes it, from display OKLab L 0.55 to
0.85, hue kept (the clear sky; decisions.md "Highlight chroma through
AgX's shoulder"); `--overlay grade|perf|nr|settings` opens a panel at startup (it is in captures;
repeat the flag for several).
`N` toggles the neural rendering panel (cursor free, like `G`): the settings of
DLSS5VKLayer's helper (enabled, passes, working scale, style, intensity, tone,
structure, the edit's detail / colour / guard, split view, debug view), each
change sent with `dlssnr-shmctl /tmp/dlssnr-<uid>/shm.bin set KEY VALUE`
(sliders on release). It needs the helper running (`dlssnr-helper start`) and
the game launched with `VKLayer_DLSS5=1`; otherwise the panel says so. A look
reference only (decisions.md "Neural rendering as a look reference"). The
model edits the presented frame, panels included.
`F3` toggles the performance overlay (passive, top right, the cursor stays
captured): FPS, frame / CPU / GPU ms, per-pass GPU ms, a 5 s frame-time
graph, AVG / 0.1% / 1% / 5% low / MAX FPS over the last 10 s. x% low =
1000 / mean of the slowest ceil(x% n) frames (`frame_stats.h`). `F4` (or its
Record button) records every frame to `meridian-<timestamp>.csv` in the
working directory (`frame,frame_ms,cpu_ms,gpu_ms,<one column per GPU
pass>`; the path is relative to the cwd; frame_ms is present to present, cpu_ms is frame_ms minus the time
blocked on fence and acquire, GPU columns are the newest finished frame,
2 frames behind) and prints the summary on stop; a recording still
running at exit is written too, and on a write error the run keeps it
in memory and reports. `--benchmark SECONDS FILE.csv` (SECONDS > 0; not
with `--capture` or the camera velocities) is a timed run with real
frame times, static camera and no camera input (Esc still quits; the
partial recording is written): FILE.csv is checked writable up front, 60
warm-up frames, then SECONDS recorded; writes the CSV, prints the
summary, exits. `--route FILE` (only with `--benchmark`; camera_route.h,
`TIME X Y Z YAW PITCH [LABEL]` per line) flies the camera along the keys
(t = 0 in warm-up, then real seconds since recording started; a label
starts a segment). `--film FROM SECONDS FILE` keeps that part of the run as
pictures of half the size, taken at the game's own speed (unlike
`--capture-sequence`, which stops for every picture and so gives streaming
more time than it has): width, height, count (uint32), times (float), BGRA.
It needs 480 MB of memory a second at 1440p. `python3 -I tools/bench-route.py bench.csv
tools/routes/parity.route` prints per-segment avg / 1% low fps, avg ms
and the 4 heaviest passes, flagging BELOW 180 (route) and BELOW 105
(segment); hops (key intervals faster than 150 m/s) and the 3 frames
after each are left out of the segment and route rows and reported as
`hops`, while `route all` keeps every frame. The parity route (~60 s,
run it with `--trees`): meadow, grass, forest-edge, forest-interior,
aerial. `tools/routes/parity-relief.route` is the same route on the relief
patch (`--terrain assets/terrain/relief-0.5.height`, poses moved by
(x - 500, z - 500)), the number since 2026-12-03 because the user plays
there; its forest-interior end key is lifted to ground + 1.7 m (in
parity.route it is 9.5 m underground, and the frames below the terrain
cost 21.9 ms against 9.5-11 above it).

**The pinned benchmark (2026-12-22):** `tools/benchmark.sh [native] [quality]` flies
`tools/routes/weather.route` (stand, turn, fly, forest, climb, above; a minute) path traced
while the weather turns, and prints the mean, the 1 % and 0.5 % lows, the worst frame and the
mean change from one frame to the next. Speed is judged at native (DLAA) and DLSS Quality
only; numbers at lower render sizes don't count. Wanted: 60 fps at native, 90 to 120 at Quality.

## The editor

The editor is a program of its own, `build-release/game/meridian-editor`,
around the same game: `./play.sh --editor` starts it with play.sh's flags,
and it takes every flag `game` does. `game` holds no editor code and refuses
`--editor` and `--editor-command`. It opens in the editor, a docked engine UI
over the 3D view (`engine/include/meridian/editor/`); `F1` switches to the
game and back.
The view stays open in the middle; panels dock around it and can be
dragged, tabbed and closed (Window menu: show them again, Reset layout).

- **Navigation**: hold the right mouse button over the view to look
  around; WASD, Space/Ctrl, Shift as in the game; the mouse wheel while
  flying scales the fly speed (also the toolbar's speed slider). `F`
  toggles walking while flying. Left click selects what that pixel shows.
- **Panels**: Settings (the inspector, F2's), Grade (the G panel, when
  open), Details (debug views; the selection's kind, instance, mesh,
  material, cluster and LOD level, base colour, sun/ambient split, HDR and
  EV, with solo/hide of its instance or material), Camera (position,
  yaw/pitch, fly speed, walk, "Copy as --camera", back to start), World
  (game time, freeze, weather presets), Console, Stats (fps, frame/GPU/CPU
  wait, a frame-time graph, what was drawn, cull drops and validation
  errors, GPU passes slowest first).
- **Menus**: File (save/load a settings preset, screenshot, report bundle,
  restart with these settings, quit), View (debug views, clear solo/hide),
  World (freeze time, walk, weather), Window, Help > Controls.
- **Toolbar**: fly/walk, time, debug view, fly speed, screenshot, save
  preset, and "Restart to apply" while load-phase changes are staged.
- **Console**: the same commands everything else runs (`help` lists them):
  `set KEY=VALUE ...` (all or nothing; load-phase keys are staged),
  `get`, `reset KEY|all`, `list [FILTER]`, `load-preset FILE` (live and
  rebuild keys as live edits, load keys staged), `save-preset [FILE]`
  (everything above the baseline; default `presets/session-TIME.json`),
  `camera [X Y Z YAW PITCH]`, `select [X Y]` (render pixels; default the
  centre), `debug-view NAME`, `filter solo|hide instance|material ID |
  clear`, `capture [FILE.png]`, `weather PRESET [SECONDS]`, `wind
  SPEED[,FROM[,GUSTINESS]] [SECONDS]`, `wind-source
  [X,Y,Z,RADIUS,OUTWARD[,SWIRL]]` (nothing: removes them), `time
  [SECONDS|freeze|run]`, `reload-shaders`, `restart`, `quit`. Double quotes keep spaces in a
  word; `#` at the start of a word starts a comment. Every line run and its
  result also print to stdout; Up/Down walk the history. The Details
  panel's buttons and the View menu run these commands too, so they show in
  the console.
- **Restart** (File, the toolbar, `restart`): the game shuts down normally
  (a running F4 recording is written), then starts again from the same
  path, so a rebuilt binary is picked up, with the launch's flags minus
  `--editor-command` and `--set-at`, plus every live edit and staged
  change as `--set`, and the camera.
- F6 report bundles' repro line carries the live edits as `--set`, and
  drops `--editor`, `--editor-command` and `--set-at`.
- `--editor-command LINE` (repeatable): console lines run when the editor
  opens. Scripted runs (captures, benchmarks) start in the game; with
  `--editor` in a capture run, the editor is drawn into the
  capture (a check of the UI; input stays off in scripted runs).

A selection keeps the debug targets for the frame of the click only:
kept targets turn the visibility buffer path off (`visibilityActive`), so
the editor does not keep them all the time, and switching to a debug view
still waits for the GPU once.

## Settings: the registry, presets, the inspector

Settings migrated to the registry (`engine/include/meridian/control/`;
docs/history/designs/2026-12-21-settings-and-commands-design.md) are set
the same way from every side. Each value comes from layers, last one
wins: the code's default, `presets/baseline.json` (the project's
baseline, checked in; empty for now), `--settings FILE` presets
(repeatable, later wins), the command line (`--set KEY=VALUE`, and the old
flags and `--effects` keys that are now aliases for registry entries, in
the order given), then live edits.

- `--set KEY=VALUE` (repeatable; also a `--capture-views` view option for
  live settings): bools take on/off/true/false/1/0, enums their names.
  Out-of-range values and unknown keys are an error naming the key.
- `--settings FILE.json`: a preset, `{"settings": {"key": value, ...}}`
  (bools true/false, numbers, enum names as strings, vec3 as `[x, y, z]`).
- `--list-settings [text|json|markdown]`: every setting with its values,
  default, phase, old flag, and where its current value came from (the
  layer and the flag or file), then exits. `json` is for agents; the table
  below is `markdown`.
- `F2` (or `--overlay settings`) opens the inspector: one widget per
  setting by domain, search, the layer each value came from, `reset` for a
  live edit, `[stall]` on rebuild-phase settings (changing one waits for
  the GPU) and `[restart]` on staged load-phase changes, which "Restart
  with these settings" applies by starting the game again with the launch's
  flags, every live edit and staged change as `--set`, and the current
  `--camera`. Each committed edit prints as the `set KEY=VALUE` line that
  repeats it (a slider when released).
- `--set-at FRAME KEY=VALUE` (repeatable): a live edit after that frame, as
  the inspector makes one; for capture runs that check live and rebuild
  changes. Load-phase keys are refused (they need a restart).

Phases: **live** takes effect on the next frame; **rebuild** waits for the
GPU and recreates targets or pipelines (temporal history resets);
**load** only at launch. A `--capture-views` line may not change a
rebuild- or load-phase setting from the launch's.

The registered `--effects` keys (`cloud-base-light`, `voxel-brick-hiz`)
are settings now, set from the command line layer; a later `--effects` or
`--look` still replaces them with the rest of the set, as before. The
grade file's `effectCloudBaseLight` is the settings' user layer (under
presets and the command line; unused when `--effects` is given, as before);
the G panel no longer has its slider (the inspector does), and the panel's
Save writes the value the file was loaded with.

| Key | Values | Default | Phase | Old flag | What it does |
|---|---|---|---|---|---|
| `exposure.adaptation` | 0.01 .. 100 | `1.5` | live |  | How fast the exposure follows the light (1/s). |
| `exposure.bias` | -5 .. 5 | `0.8` | live |  | EV brighter than putting the picture's mean at grey would be. |
| `exposure.daylight-bias` | -5 .. 5 | `0` | live |  | EV brighter than that reading. |
| `exposure.daylight-meter` | on, off | `on` | live |  | Never darker than a light meter's reading in the open, so white clouds stay white. |
| `exposure.dusk-fade` | 0 .. 1 | `0.3` | live |  | EV darker for each halving of the light under exposure.dusk-from. |
| `exposure.dusk-from` | 1 .. 120000 | `20000` | live |  | Daylight (lux) under which the picture darkens toward night. |
| `exposure.dusk-most` | 0 .. 10 | `4` | live |  | Most EV that takes away. |
| `exposure.night-sight` | 0 .. 1 | `0.6` | live |  | How far the picture loses colours and favours blue in the dark, as eyes do. 0: a camera's. |
| `exposure.local-from` | 0 .. 10 | `1.6` | live |  | Stops a region may be brighter or darker than grey before it is exposed on its own. |
| `exposure.local-highlights` | 0 .. 1 | `0.3` | live |  | Share of what is over that a bright region keeps: less brings back clouds over dark land. 1: all of it. |
| `exposure.local-shadows` | 0 .. 1 | `0.8` | live |  | The same for a dark one: less lifts shade. |
| `exposure.glare` | 0.1 .. 100 | `1` | live |  | The brightest twentieth stays under this whatever the daylight meter says: a low sun lights the sky far more than the ground. |
| `exposure.glare-fade` | 0 .. 1 | `0.2` | live |  | EV darker for each halving of that brightest twentieth under a daylit cloud: a sunset isn't as bright as noon. |
| `exposure.highest` | -10 .. 24 | `18` | live |  | EV100 the exposure never goes over. |
| `exposure.highlights` | 0.1 .. 100 | `2` | live |  | The brightest twentieth of the picture stays under this (white is about 3). |
| `exposure.lowest` | -10 .. 20 | `-7` | live |  | EV100 the exposure never goes under. |
| `exposure.shade-lift` | 0 .. 12 | `3` | live |  | EV the exposure may rise over the open landscape's, in shade. |
| `forest.patches` | on, off | `off` | load: baked by setPlacement while the scene loads | `--forest-patches` | Bakes forest patches: each cell's trees as 4 m voxel clusters, drawn instead of the trees where a 4 m voxel projects under the voxel LOD threshold. |
| `geometry.visibility-buffer` | on, off | `off` | rebuild: recreates the render targets and scene pipelines, which resets temporal history | `--visibility` | Cluster lists draw depth and a visibility id, shaded once per pixel by a fullscreen resolve. |
| `lighting.sky-reflection` | mix, filtered, horizon, filtered-horizon | `mix` | live | `--sky-reflection` | The sharp sky in the ambient reflection: mix blends it with the probes' rough irradiance; filtered keeps it only below roughness 0.4; horizon also occludes reflections a normal map tilts below the surface. |
| `path-tracing.bounces` | 1 .. 16 | `4` | live |  | Surfaces a path visits before it stops; fewer is faster and darker in deep shade. |
| `path-tracing.cap` | 0 .. 1000 | `16` | live |  | Most exposed luminance one path's indirect light may add (grey is 0.18): lower is calmer and loses light. 0: no cap. |
| `path-tracing.memory` | on, off | `on` | live |  | Remembers the light surfaces send back, over any number of bounces, and ends paths at their second surface where it is known: faster and calmer. Off: every path follows path-tracing.bounces surfaces. |
| `path-tracing.motion-sharpness` | 0 .. 1.5 | `0.5` | live |  | Gives a moving picture back the sharpness the denoiser takes from it; less of it the closer it renders to full size. 0: off; more than 1 looks harsh. |
| `path-tracing.sharpness` | 0 .. 1.5 | `0` | live |  | The same for a picture at rest, which loses less. |
| `path-tracing.samples` | 1 .. 8 | `1` | live |  | Paths per render pixel and frame. The cost grows with it, the noise shrinks. |
| `renderer.path-tracing` | on, off | `off` | rebuild: recreates the render targets and the upscaler, which resets temporal history | `--path-tracing` | The whole scene path traced instead of rasterized, denoised by DLSS Ray Reconstruction (which it turns on). F9 switches. Needs --ray-tracing on, or this setting on, at launch. |
| `shadows.cascade-blend` | 0.05 .. 0.75 | `0.15` | live | `--cascade-blend` | Share of each sun cascade's radius over which it cross-fades into the next, coarser one. A narrow band shows as a step from soft to sharp shadows. |
| `sky.cloud-base-light` | 0 .. 2 | `0` | live | `--effects cloud-base-light` | Light deep inside clouds and at their bases (0 = off). |
| `sky.cloud-block` | 1 .. 4 | `2` | live |  | One pixel of every block x block is marched a frame, each in its turn: 1, 2 or 4. |
| `sky.cloud-change` | 1 .. 7200 | `300` | live |  | Seconds a sky takes to sweep over a stretch of land in another's place when the weather changes. |
| `sky.cloud-eddies` | 0 .. 4 | `1` | live |  | Turbulence in grown clouds finer than the grid they grew on, seen up close: times what eddies there would do. |
| `sky.cloud-kinds` | 1 .. 8 | `3` | live |  | Most skies of one height in memory at once; the likest of them stand in for the others. Each takes about 0.7 GB. |
| `sky.cloud-light-cell` | 1 .. 200 | `20` | live |  | The light in grown clouds is kept in cells at least this wide (m). Read when they load. |
| `sky.cloud-light-rate` | 0.1 .. 60 | `0.5` | live |  | Times a second the light inside moving clouds is gone over, at any frame rate. More follows faster and costs more. |
| `sky.cloud-light-memory` | 1 .. 512 | `16` | live |  | Passes the light inside moving clouds remembers. More is smoother and lags. |
| `sky.cloud-looks` | 1 .. 240 | `8` | live |  | Times a second each pixel's clouds are looked at, at 60 frames a second and more; slower frames do no more work each. Fewer is faster and slower to settle after a turn. |
| `sky.cloud-rest` | 0 .. 3 | `2` | live |  | Times that is halved, at most, where clouds are even and change little: edges, and what comes into view, keep all of it. 0: looks everywhere alike. |
| `sky.cloud-far` | on, off | `on` | live |  | High clouds seen from far below have a picture of their own, looked at less often. Off: they are marched with the others. |
| `sky.cloud-far-looks` | 0.5 .. 240 | `2` | live |  | Times a second each pixel of that picture is looked at. |
| `sky.cloud-loop-fade` | 0.1 .. 600 | `20` | load: read when the clouds load |  | Seconds the end of a cloud series takes to dissolve into its start. |
| `sky.cloud-ray-steps` | 0 .. 256 | `5` | live |  | Samples a pixel of the shadows grown clouds cast through the haze, and so of the beams between them. 0: none. |
| `sky.cloud-skylight` | 0 .. 8 | `1` | live |  | Times the sky's light in grown clouds: 1 is what the atmosphere gives, more turns their shade toward the sky's color. |
| `sky.cloud-spread` | 0 .. 4 | `1` | live |  | How unevenly clouds lie over tens of kilometers, around what the weather asks for: 0 is the same amount all over. |
| `sky.cloud-spread-size` | 5000 .. 400000 | `60000` | live |  | How far apart (m) thick and clear stretches of sky are, about. |
| `sky.cloud-steps` | 64 .. 2048 | `768` | live |  | Most steps along a view ray through grown clouds. Too few cut far clouds off. |
| `sky.cloud-stride` | 0.25 .. 4 | `1` | live |  | Times how far apart the view rays' steps in clouds are. More is faster, and grainier seen from above and at thin edges. |
| `voxels.brick-hiz` | on, off | `off` | live | `--effects voxel-brick-hiz` | Voxel bricks tested against the depth pyramid: phase 0 against last frame's, its rejects retested in phase 1 against this frame's. |
| `land.on` | on, off | `on` | live |  | Where the terrain has a .ground.json: rock and ground as real relief near the eye and in their own colours far away, while path tracing. |
| `land.relief` | on, off | `on` | live |  | Rays and light walk over the land's texels: stones, cracks and ledges finer than its triangles have depth and shadow, and no change of detail is seen. Off: some 2 ms less on an RTX 4080. |
| `land.stands` | on, off | `on` | live |  | The stones and plants that stand on the land. |
| `land.leaf-pixels` | 0 .. 4 | `1` | live |  | Blades of grass and leaves thinner than so many pixels have the light of their whole tuft and not each its own: calmer, above all in motion. 0: each its own, as in a photograph, and restless. |
| `land.seen` | 0.02 .. 3 | `1` | live |  | How far off stones and plants are there and not painted on the land. 1: until they are five pixels large. |
| `land.things` | 0 .. 20 | `2.5` | live |  | GPU milliseconds a frame for putting stones and plants into the traced scene; if it takes longer, they are painted from nearer on. 0: whatever it takes. |
| `land.grey` | on, off | `off` | live |  | The terrain in plain grey, to judge its shape. |
| `land.wait` | on, off | `off` | live |  | Each frame waits until all of the land near the eye is made: for pictures, not for playing. |
| `land.check` | on, off | `off` | live |  | Compares the land the GPU makes with what the CPU makes of the same recipe, and prints how far they are apart when the terrain is let go; and what the cook store holds with what would be made anew. Slow. |
| `land.budget` | 0.2 .. 20 | `1` | live |  | GPU milliseconds a frame, at 60 a second, for making land that is newly near; three times as many while much of what is in view is missing. |
| `land.memory` | 0 .. 32768 | `0` | live |  | MiB of GPU memory for the land near the eye. When it is full, what hasn't been of use for longest goes; if all is needed, everything gets a little coarser. 0: three eighths of what the GPU has. Read when a terrain is loaded. |
| `land.coarser` | 0.25 .. 64 | `1` | live |  | All tiles of the land so many times coarser than the picture asks for: to hold one level of detail against the next (tools/land-levels.py). |
| `wind.plants` | on, off | `on` | live |  | Plants move in the wind while path tracing. |
| `wind.reach` | 0 .. 500 | `60` | live |  | Plants this near (m) move branch by branch; beyond it only their stems sway. The cost grows with it. |
| `wind.strength` | 0 .. 10 | `1` | live |  | Times the weather's wind speed, for plants only. |

## Path tracing

`--path-tracing on` (or `F9`, after a launch with `--ray-tracing on`, which
builds the ~2 GB of ray tracing structures) draws the whole scene by path
tracing: camera rays, sun, sky, leaves and ground light each other with no
shadow maps, probes or ambient tricks. DLSS Ray Reconstruction, which it
turns on, denoises and upscales; `--dlss-mode` picks the render size as for
raster. The `path-tracing.*` settings change live. A prototype: the trees do
not move in the wind, blended surfaces are not drawn, and distant trees are
their full meshes.

## Live shader reload

In an interactive run (game or editor), saving a file under
`engine/shaders` compiles the shaders that use it (the build's own
`shaders` target) and swaps the new pipelines in between two frames; the
old ones keep drawing meanwhile. A small shader takes 0.2-0.3 s; one most
of the scene uses (`lighting.glsl`) several seconds. The result, or the
compiler's errors with file and line, goes to the console and stdout; after
an error everything keeps running as it was. `reload-shaders` does the same
on request (scripted runs do not watch the files). A shader that only runs
while the world loads needs a restart (the log says so), and one whose
bindings or push constants changed needs a rebuild, since the C++ side has
to match.

## Debug views and the report

`F5` cycles the debug views (none, base-color, lod, stretch, sun,
ambient, specular, luminance, normal, roughness, motion, depth,
cascades, wind); `--debug-view <name>` starts with one
(captures too). A view replaces the
tonemapped frame with render-sized data read before the upscaler (no
DLSS/TAA smear): `base-color` the diffuse albedo the shading used (base
colour x (1 - metallic); voxels their mean leaf colour); `lod` triangle
clusters green (DAG level 0, full detail) to red (level 7+), voxel
clusters blue to violet by level, far cells cyan, terrain grey, sky
black, each cluster a slightly different brightness (0.7-1.0 of its
colour, a per-cluster hash, so borders show). Legend at full brightness
(sRGB; `lodViewLegend`, renderer_debug.cpp, from debug_view.frag's
formulas; every report also writes it as `legend.txt`):

| kind | level 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7+ |
|---|---|---|---|---|---|---|---|---|
| triangles | #72ff6c | #abff6c | #d2ff6c | #f2ff6c | #fff06c | #ffd06c | #ffa86c | #ff6c6c |
| voxels | #7caeff | #7c95ff | #827cff | #9f7cff | #b67cff | #ca7cff | #dc7cff | #ec7cff |
| far cells | #61cbcb | #69dada | #6fe7e7 | #76f3f3 | | | | |

Terrain #898989, sky #000000. Voxel clusters reach DAG level 11 at
~5-9 km (all drawn as 7+).

`stretch`: the base colour texture on the surface, hue by the ratio of its
texel density along its two principal directions (green 1:1, yellow 2:1,
red 4:1 and over; per triangle, since UVs are linear on one) over an
8 x 8 checker of the texture (dark squares 0.6); grey where there is no
texture (terrain, voxels, untextured), black on the sky. `sun`,
`ambient`, `specular`: one part of the light, exposed, before contact
shadows, bloom and the grade, through a neutral tonemap (colour / (1 +
luminance), so hue and the ratios between the three stay): sun = sun
diffuse + specular (leaf transmission included), ambient = sky, ground
and probes (diffuse + specular), specular = sun + ambient specular.
Blended surfaces and the sky write none (black). `luminance`: the HDR
frame (after contact shadows and clouds, before the grade) in EV from
18% grey after exposure, rounded, one colour each (`luminanceViewLegend`,
also in `legend.txt`):

| EV | <=-5 | -4 | -3 | -2 | -1 | 0 | +1 | +2 | +3 | +4 | >=+5 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| sRGB | #2a0050 | #3a20b0 | #2060e0 | #20a8c8 | #30a040 | #808080 | #c8c830 | #f0d000 | #f08800 | #e02010 | #ffffff |

`normal`: the world normal the shading used, 0.5 + 0.5 n shown as sRGB
(facing up is light green). `roughness`: black 0, white 1. `motion`:
movement since the last frame in render pixels, hue the direction,
brightness the square root of the length over 32 pixels, black where
nothing moved. `depth`: distance from the camera, white at 0.1 m, a fifth
darker per factor of 10, black at 10 km, a thin line at every doubling; sky
blue. `cascades`: the sun shadow map a surface reads, by its distance (near
a map's edge the surface may already read the next): red, orange, yellow,
green, cyan, blue, violet, pink from the finest to the coarsest, both
colours where two blend, darker where the surface is steep; grey where none
reaches and with `--shadows rt`. `wind`: the wind 2 m above the ground, gusts
included: blue calm, green 5 m/s, red 20 m/s and over, arrows the way it
blows. The sky is black in all but `motion` and
`depth`.

`F7` freezes the game clock (wind, clouds, weather; `--freeze-time` starts
frozen); the camera, exposure and TAA keep running. `F8` cycles solo/hide
of what the crosshair (the render's centre) shows: solo-instance,
solo-material, hide-instance, hide-material, off; it picks on the first
step (one hitch: the debug set) and keeps that target for the cycle, and
prints `Filter: <step> <id> (<name>)`. `--debug-filter <step> N` does the
same after frame N of a capture run. The debug mesh shaders drop the
clusters (depth pre-pass too, so what is behind shows), the terrain (solo)
and the voxel quads, far cells discard; shadows, GI probes and blended
surfaces still see everything, and voxels have no material (solo-material
removes them). With a view or a filter on, the forest edge `--trees`
costs GPU 32.53 ms (scene early 16.45) against 24.25 (10.89) off (measured
when the early scene pass was one timer, "scene early", since split into
scene sky, masked, terrain, opaque and voxel trees). A magenta crosshair
marks the render's centre pixel while a view is on (the mouse stays
captured). `F6` (or `--report-at N`: at frame N of a capture run) writes a
bundle to `~/meridian-reports/<YYYY-MM-DD_HH-MM-SS>/` and prints `Report:
<dir>`: `shot.png` (that frame without the view or crosshair, lossless),
`views/<view>.png` (every view of the same frame), `legend.txt` (the lod
and luminance views' colours), `pixel.json` (the
centre render pixel: kind sky/triangles/voxels/far cell/terrain, instance
id and placed, mesh and material index and glTF names (`mesh_name` is
`<file>/<glTF mesh name>#<primitive>`), cluster index and DAG level or
far cell and level, distance in m, the views' values: base colour, lod,
stretch (`texels_per_m`, `ratio`), `light_cd_m2` (sun and ambient, each
diffuse and specular, haze transmittance applied: their sum plus haze
inscatter and emissive is the HDR value), `luminance` (`hdr_cd_m2`,
`ev_from_grey`, the `exposure` it was shaded with); `filter` and
`time_frozen` in effect), `look.json` (the
look in effect, grade file format) and `repro.txt`: a command line that
reproduces the view with `--capture <dir>/repro.png` (every original flag
except pose, sun, look and run control, then `--camera`, `--sun`, `--grade
<dir>/look.json`, `--frames` = the report frame in a capture run, 120
interactive, and `--game-time S` when the game time differs from what
those frames step to; `--freeze-time --game-time S` when frozen). Its
second line is the same shot as a `--capture-views` line named after the
bundle (the launch's view options, e.g. `--weather`, move onto it rather
than the first line's kept flags), so `cat ~/meridian-reports/*/repro.txt`
is a view list. The
filter is in the shot but not in repro.txt. `--game-time S` starts the
game clock (wind, clouds, weather) at S seconds. While a view or the report is on, the
scene pipelines are swapped for their debug set (one hitch); off, nothing
of it exists.

## Captures

Automated visual check (deterministic, ~4 s, exit code 1 on any Vulkan
validation error):

```bash
./build/game/game --camera X Y Z YAW PITCH [--sun X Y Z] [--scatter N] [--trees] [--lod-error PX] --capture out.png [--frames N]
```

`--capture-views FILE DIR` renders a list of views in one launch (one
load, one `flock` for the whole list), each to `DIR/<name>.png` (a name
ending in `.pfm` writes `DIR/<name>`, the linear HDR image). A line of
FILE is a view name, then view options; blank lines, `#` comments and lines
starting with `flock` (a repro.txt's command line) are skipped. View
options, which change without a reload: `--camera`, `--sun`, `--moon`, `--grade`,
`--haze`, `--fov`, `--bloom`, `--effects`, `--game-time`,
`--freeze-time`, `--time-scale`, `--weather`, `--weather-front`,
`--debug-view`, `--debug-filter` (its frame counts from the view's
start), `--frames`, `--sky-reflection`, `--foliage-roughness-floor`,
`--foliage-specular-aa`, `--voxel-self-shadow`,
`--camera-velocity`, `--camera-angular-velocity`, `--camera-yaw-rate` (the
view's motion, ending at its `--camera` on its last frame; the line, or the
launch, must give `--frames`).
Every other flag needs a reload and is the launch's only (`--trees`,
`--placement`, `--voxel-lod`, `--far-field`, `--gi`,
`--shadows`, `--aa`, `--lod-error`, `--clouds`, ...); a view line that
gives one is an error. The launch's own view options are every view's
defaults; a line overrides them. A line's `--effects` replaces the whole
set, a `--look` preset's effects included (`--look clearings`:
`cloud-shadow=0.6,cloud-footprint=1,shade-light=1`), so an A/B line restates
them. Words split on whitespace (no quoting).
Not with `--capture`, `--benchmark`, `--reference` or camera velocities.
With `--capture-surfaces` every view also writes `NAME-depth.pfm` (metres before the camera), `NAME-normal.pfm`
and `NAME-diffuse.pfm`, render-sized. `python3 -I tools/land-levels.py DIR VIEW...` reads them for views called
`VIEW-1`, `VIEW-2`, `VIEW-4` with `--set land.coarser=` 1, 2, 4: how many pixels the land's surface moves where one
level of detail is swapped for the next (99.9 % of it must stay under one).
With `--capture-records` every view also writes `NAME-records.txt`: every record of the traced scene, sorted, under one
line for each kind of thing (hand-placed, placed, moving part, land tile, stand) with its number and a fingerprint.
Path traced pictures don't repeat exactly; this does, with `--set land.things=0 --set land.memory=5000 --set land.wait=on` (`land.check=on`
adds a fingerprint of each tile's triangles). `tools/scene-check.sh` compares two builds or two runs by it.

Each view starts with `Renderer::cut()`, which leaves the renderer as a
fresh launch's first frame finds it (temporal histories: the DLSS reset
flag, TAA, clouds, motion; GI probes and ground cache, cleared; sun cascades, terrain and far shadow
maps; depth pyramid; exposure back to its initial EV, after which the meter
jumps to its target for the first 30 frames (as at launch) instead of easing,
so a view shows the settled exposure at any `--frames`; jitter and noise
frame index back to 0), then renders `--frames` (120) frames like a single
capture and prints `View i/N: name` and the lines a single capture prints
at its end (`Rendered ...` with that view's validation errors and drops,
`GPU passes:`, cull list need), the run's most-in-a-frame figures restarted
per view. `tools/capture-sheet.py DIR [OUT.jpg] [--columns N] [--width PX]`
tiles the folder's PNGs in the order written into one labelled JPG
(default `DIR/sheet.jpg`).

## Reference path tracer

`--reference SPP` (SPP >= 1; with `--capture`; builds the TLAS and BLAS; not with `--benchmark`,
`--capture-sequence`, `--capture-albedo`, `--capture-guides` or camera velocities; needs
native rendering: DLAA or `--render-scale 1`) is the
reference path tracer (spec `docs/history/designs/2026-11-23-reference-path-tracer-design.md`,
renderer_reference.cpp, reference.comp): after the `--frames` warm-up the
exposure and game time freeze and every frame adds one path traced sample
per pixel (TLAS + heightfield, materials through surface.glsl as the raster
path) to an accumulation that replaces the upscaler's output, bloom off;
after SPP samples the capture saves it and the run prints `Reference: N
spp, total S s, noise P%` (median over 16x16 tiles of the relative standard
error of the tile mean); `reference` in `GPU passes:` is one sample's ms.
`--reference-mode radiance|albedo|white|leaf|sun` (default radiance):
`albedo` accumulates the primary hit's diffuse albedo (compare with a raster
`--capture-albedo`); `white`, `leaf`, `sun` are the integrator's furnace
checks. Compare against a raster capture with `--effects pom=0 --bloom 0 0`
(and `--streamed off` where meadow shows) via `tools/reference-compare.py`.
Known differences: the reference's terrain is the bilinear heightfield
(no near detail displacement), blended materials trace as opaque, distant
trees are their full geometry (the raster's voxels are what is judged).
`--capture-albedo FILE.pfm` (with `--capture`) also saves the linear
diffuse albedo the shading used on the same frame (scene attachment 3,
kept alive for the run by `Renderer::enableAlbedoCapture`; the sky reads
0.5).
A `.pfm` capture path writes the linear HDR image the tonemap reads
(the upscaler's output, pre-exposed) instead, for luminance ratios.
`--capture-guides PREFIX` (with `--capture`) saves the scene attachments
as the frame left them, render-sized, as `PREFIX-{diffuse,motion,specular,
normal,sun}.pfm` (motion in r, g; specular albedo and normal + roughness
exist only under `--rr on`, otherwise that file fails with a message;
sun is pre-exposed). `python3 -I tools/pfm-diff.py A.pfm B.pfm` prints the
per-channel mean and max |a - b| (exit 1 on a size mismatch or NaN/Inf).
Under `--rr on` two runs differ even with `--placement off` (0.60/255 on
the image; the pre-exposed sun buffer by ~0.4%, diffuse, specular, normal
and motion exact), so compare the sun buffer against a floor run.

## Motion gates

Motion sharpness: add `--camera-velocity X Y Z` (m/s) and/or
`--camera-angular-velocity YAW PITCH` (rad/s; `--camera-yaw-rate YAW` is
short for `YAW 0`), fixed 1/60 s steps ending at
`--camera`, and compare with the still capture of the same view:
`python3 -I tools/image-gates.py laplacian motion.png` (Laplacian std:
the gate is the motion frame's absolute sharpness, minimums anchored to
TAA v2; `ratio` is the informational motion/still column; also
`shimmer`, `ssim`, `diff`). The whole motion gate set runs with `tools/motion-gates.sh BUILD OUT [game args]`
(`GPU_RUNS=5` adds per-pass GPU medians). `--capture-sequence N` also
saves `<capture stem>_NNN.png` every N frames (fly-throughs,
time-lapses); per-pass GPU ms of such runs are inflated by the readbacks.

## Field of view, haze, anti-aliasing

`--fov DEGREES` (horizontal, 30 < x < 150, default 70, matched to the Chlorophyll
frames; `verticalFov` in camera.h derives the vertical angle from the window
aspect every frame) sets the field of view. Interactive runs also read
`fovDegrees` from the grade file (explicit `--fov` wins); the G panel's "Field
of view" slider (50..110) saves, loads and resets with the Look. Captures
taken before this change used ~101 degrees horizontal (fixed fovY 1.2 rad), so
old views and gate images are not comparable.

`--hour H` puts the sun, the moon and the stars where they stand at that hour (the sun's own: at 12 it
is highest); `--day-length MINUTES` moves them on, a day in that many minutes of game time (0, the
default: they stand still); `--sky-place LATITUDE DAY-OF-YEAR MOON-AGE` says where and when (47 172 12:
midsummer, a moon nearly full; its age in days since it was new). Of `--sun` and `--hour` the last one
counts. In the game: `hour [HOUR] [MINUTES]` in the console, and the G panel's sliders.

`--haze clear|clean|fair|summer|summer-hazy` picks the aerosol (`--look clearings`: fair, a clear day by
Europe's means over the years, AOD 0.06 with a scale height of 1.5 km. Otherwise clear:
summer's boundary layer with a third of its aerosol, AOD 0.01 in the layer
plus 0.01 above (startup: `Haze layer: ... AOD 0.01 + 0.01 above`): clear air after a front, as the
reference aerials show; summer: a clean summer day's boundary layer, AOD
0.03 from the valley floor (5th percentile of the terrain) to 1.2 km above
it with a smooth top, plus a free-troposphere background (H 2 km) with 0.01
above the top, ~0.05 in all over the floor; both print `Haze layer:` at
startup; summer-hazy:
haze through the ~2 km boundary layer, ~45 km visibility on the Napf ridges, grey sky;
clean = Bruneton's very clean defaults, for A/B).

`--aa dlss|taa` picks the anti-aliasing: DLSS (default; DLAA at
native 1440p unless `--dlss-mode` says otherwise; falls back to TAA with
the log line `DLSS unavailable: <reason>; using TAA` when NGX reports no
Super Resolution, e.g. non-NVIDIA GPUs or the `-DMERIDIAN_DLSS=OFF` build), or our
own TAA at native resolution (taa.comp, the fallback, an A/B). `--rr on|off` (default off: Super
Resolution DLAA, ~2.3 ms at 1440p against RR's ~4.7, decisions.md) picks
Ray Reconstruction under DLSS, an A/B
(preset F, `kRayReconstructionPreset` in dlss.cpp; falls back to Super
Resolution DLAA with `DLSS Ray Reconstruction unavailable; using Super
Resolution`); `--rr-preset D|E|F` picks another one. `--dlss-mode dlaa|quality|balanced|performance` (default
dlaa) and `--dlss-preset E|F|J|K|L|M` (Super
Resolution only; default: M for DLAA, Quality and Balanced, NGX's own
for Performance, `defaultPreset` in dlss.cpp; A/B override) set DLSS. `--render-scale S` (0 < S <= 1, default 1) renders the scene
at the display size times S for TAA (`--aa taa`); DLSS picks its own render size.
Startup prints `Render WxH, display WxH, jitter phases N, mip bias B,
DLSS|DLSS Ray Reconstruction|TAA` and, with the DLSS module, `DLSS: SDK
310.9.16, Super Resolution ..., Ray Reconstruction ... (preset F)`.

## Weather and clouds

Weather: `--weather clear|fair|scattered|broken|overcast|storm` (default `fair`; scattered = fair cumulus at coverage 0.6),
`--time-scale X` (game seconds per real second), `--weather-front
SECONDS` (blend from the start preset to overcast over that many game
seconds; the change enters at the front line 60 km upwind and travels
with the wind), `--wind SPEED[,FROM[,GUSTINESS]]` (the preset's wind
changed: m/s 10 m above open ground, degrees it comes from clockwise from
north, 0 .. 1 with 0.3 a neutral atmosphere's gusts), `--wind-source
X,Y,Z,RADIUS,OUTWARD[,SWIRL]` (repeatable: air blown out of or around a
point, m and m/s). Capture runs print the exposure (EV100), the sky
irradiance with clouds and clear (x sun), the open-ground illuminance (lux) that bounds the exposure (the shade bound, exposure.comp: at most 3 EV over an open landscape's, on the displayed image, so a grade file's `exposureEv` darkens open views but not shade held at the bound), and the weather at the camera (coverage,
type, wind speed and the direction it comes from, gustiness, game time).
`--cloud-volume PATH` replaces the noise clouds with ones grown ahead of time by
`tools/clouds`: a `.clouds` file is one moment of them, a folder of those a
series, played by game time and over again. It lies everywhere, whatever the
weather; given again, more layers.
`--skies FILE.json` (the game's: `presets/skies.json`) lets the weather choose: per
height (low, middle, high, storm) a family of such folders, each with the share of
the ground its clouds cover. A weather asks for so much cover of each height;
around that the amount varies over tens of kilometers (`sky.cloud-spread`,
`sky.cloud-spread-size`), and each tile of some 6 km (more for higher clouds)
shows the family's sky nearest to it. Skies load as they are needed, at most
`sky.cloud-kinds` of a height; new weather sweeps over a tile with the wind in
`sky.cloud-change` seconds once its sky is there.
`--moon X Y Z` places the moon (toward it); left out, it stands across the sky
from the sun, nearly full. Its phase follows from the two. Once twilight is
fainter than its light it lights the scene in the sun's place; stars and the
air's glow show while the sun is down.
`--clouds off` skips the cloud march, composite, cloud shadows and sky
capture (A/B). Ambient light (diffuse irradiance, the specular sky
fallback) includes the clouds through the sky capture, taken at the
camera. Front time-lapse: `--weather fair --weather-front 600
--time-scale 600 --capture-sequence 20 --frames 1200` from the ground or
above-layer view (the overcast deck reaches the camera after ~800 frames).
Surfaces (mesh.frag, terrain too) multiply the sun by `cloudShadow` at
their flat world position: the shadow map within ~13.8 km of the camera
(horizontally and across the sun), blended over 1.5 km into the
coverage-based fallback beyond (`1 - k R` per crossing, darkened by the
number of clouds a low sun's ray crosses; calibrated against the map);
the map fades out as the sun sets (6 to 3 degrees).
`--dump-weather-map out.png` saves the weather map after the last frame
(R coverage, G type, B precipitation; row 0 = north) and prints its
window; two dumps at `--time-scale 0` and `--time-scale 60 --frames 60`
show one game minute of drift.

## LOD, placement, far field, GI, shadows

`--lod-error PX` sets the LOD threshold (default 1 pixel; 0 = full
detail, for A/B); `--bloom INTENSITY SCATTER` sets the glare (default
0.015 0.7; `--bloom 0 0` = off, for A/B); `--effects pom=0,pom-depth=3,pom-shadow=0,terrain-detail=1,sward=0,canopy=0,micro=0,micro-strength=.5,contact=0,contact-length=2,bloom=0,cloud-outline=1,cloud-footprint=1,cloud-base-light=1,cloud-cirrus=1,cloud-cells=2,cloud-flat-base=1,cloud-sun-march=1,cloud-forward-diffuse=1,cloud-cirrus-veil=1,cloud-shadow=0.6,aerial-distance=0.5,cutout-bias=0,taa-stable=0,gi-clumping=0,shade-light=1,ground-canopy=1,grass=0,far-matte=1`
sets the live effect toggles (defaults = normal rendering; for A/B; `cloud-sun-march` (default 0) lets the clouds' sun march leave the layer at the tallest top the weather cells allow and take 8 steps (5.1 km) before the cloud shadow map, which removes the embossed contour lines and rings that the map's lobe edges drew on cloud undersides and tops (decisions.md "Cloud contour lines: the sun march's shadow-map handover"); `cloud-forward-diffuse` (0..1, default 0) gives the clouds' diffuse light a forward bias while the sun optical depth is low, so toward the sun the bright rim grades into the body (same entry); `cloud-cirrus-veil` (0..1, default 0) turns the cirrus into a faint soft veil: streaks up to 3x wider across the wind with soft edges, bent, half as opaque (decisions.md "Cirrus as a veil"); `cloud-flat-base` (0..1, default 0) gives cumulus level, greyer bases under billowed tops: a narrower base ramp, half the erosion at the base, and the sun's in-scatter darkened over the lowest 14 % of the layer (decisions.md "Cloud flat bases"); `cloud-cells` (0..3, default 0) shrinks the weather cells to 4096 m / 2^N and thins cumulus by the square root, so fair weather is a field of more, smaller clouds; the view, the weather map, the cloud shadows and the sky capture all read it (decisions.md "Cloud cells: a field of smaller cumulus"); `cloud-shadow` (0..1, default 1) is how much of the clouds' sun shadow surfaces, GI and the sky irradiance take, `mix(1, T, S)` (Unreal's cloud shadow on surface strength; the clouds' own self-shadow keeps all of it); `aerial-distance` (0..4, default 1) scales the distance surfaces read the aerial perspective at (Unreal's aerial perspective view distance scale): below 1 less haze between the camera and the ground, the sky unchanged, 0 none (an A/B for how much of a far value is the air); `ground-canopy` (default 0) lights the GI probes' ground hits that the ground cache does not hold with the sky through the canopy above them (its hemispherical transmittance, 2 E3 of the far field's vertical depth) instead of the open sky; under a forest that sky was ~3x the path tracer's on the floor, trunks and near leaves (decisions.md "GI probes: ground hits under the canopy"); `exposure-shade` (EV, default 0 = off) exposes a forest interior for its shade, not its sky gaps: the highlight rule lets 15 % of the frame sit over white (the 85th percentile, not the 95th) and the shade cap rises to 3 + N EV over open light; open views do not move (decisions.md "Exposure for the shade"); `voxel-brick-hiz` (default 0) tests each voxel brick against the depth pyramid, last frame's in phase 0 with its rejects retested against this frame's in phase 1, and prints `voxel brick retests:` per capture (decisions.md "Voxel bricks against the depth pyramid, with a retest"); `gi-clumping` is the clumping index on the GI's paths through the far-field canopy: 0, the default, measures it from the loaded trees' far-field bakes (startup prints `Far field clumping index`), a value 0.3..1 overrides it, and 1 is the uniform medium as before, decisions.md "GI canopy clumping"); `--far-sward on|off`
(default on) sets the terrain's sward past the grass mat (`TerrainMaterial::sward`:
canopy light, clumps and no plane sheen where the grass mat grows; `sward=0` in
`--effects` turns it off per view, `canopy=0` only its view-dependent canopy light, leaving
Lambert: nearer the blades and 1.jpg from above, so the switch for aerial shots; the
default canopy light matches the blades at eye height; the far grass colour itself is
the blade-derived one in every case, these switches don't restore the old one); `--no-occlusion` draws everything in the frustum
(occlusion culling A/B). Capture runs print drawn instances, clusters,
triangles and entries dropped by full cull lists (nonzero = missing
geometry or shadow; the most in any frame of the run, main view plus the
sun shadow cascades rendered that frame, every frame drawn included: the
run waits for the frames still in flight before it reports), per list: chunks, work items,
clusters, terrain nodes, bvh nodes (the voxel lists' drops are in the total
only); a nonzero total also ends the run with a `WARNING: up to N entries
dropped by full cull lists in a frame` line on stderr. Two `cull list need,
main view|sun shadow cascades, most in a frame:` lines give each list's
largest phase, queue or bucket over the run (the main view's also terrain
nodes and retest clusters) (the need while nothing drops,
a lower bound once something does; the caps in gpu_types.h), then one
`cull list need, cascade N:` line per sun shadow cascade. A GPU-only
buffer placed outside device memory prints `warning: a N MiB GPU buffer is
outside device memory` when it is created.
They also print drawn terrain nodes (2048 triangles each), `cells N`
(placement cells visible), `far cells N` (cells drawn as far-field
voxels), `voxel trees N (bricks B, voxels V)` (voxel clusters drawn,
their bricks and voxel quads, both phases; when any draw, a `voxel quads N:
area A px = D x the render's pixels, S% under 1 px` line follows: the quads'
screen area, depth complexity and sub-pixel share), `bvh nodes N` (cluster group BVH nodes the
traversal visited), `placed N`
(placed instances), and `GPU passes:`
with GPU ms per pass (upload + tlas, terrain shadow (the shadow-height map, 0 unless the sun turned or the camera moved 1 km, or 4 km for its far window), sun shadows, terrain select, stream (only with a streamed layer), cull cells, cull early, traverse, cull clusters, voxel bricks (voxel_bricks.comp, the main view's phase 0), far shadow (the map slice, 0 unless the sun moved), atmosphere, weather, gi probes + gi ground (unless `--gi off`), the early scene pass in four: scene sky, scene masked (the masked lists' depth, or with `--visibility on` their depth and id), then with `--visibility on` scene opaque (the opaque lists) and voxel trees before scene terrain, else scene terrain, scene opaque (the opaque lists and the masked lists shaded) and voxel trees, far field, pyramid, cull late (phase 1's cull up to the cluster cull), voxel bricks late (its voxel_bricks.comp and the counter readback), scene late, voxel trees late, resolve (only with `--visibility on`), blended, clouds (unless `--clouds off`), gi albedo (unless `--gi off`), contact shadows, gi screen (only with `--gi hybrid`), aa (the upscaler), reference (only with `--reference`), bloom, exposure,
tonemap, overlay when a panel is open; they sum to the total). A
new pass is one `endPass("name")` call in `renderer_frame.cpp`. Since 4f316ce "cull clusters" and
"cull late" no longer include the voxel bricks: to compare with figures from before it, sum each
pair (cull clusters + voxel bricks, cull late + voxel bricks late).

## Views, trees, scatter, placement layers, far field, GI and shadow modes

Useful views (Napf terrain; ground 1354.2 m at the start): the default
start is eye height on a ridge top at (1119, -431), 1.5 km east of the
Napf summit (-359, -465, 1406.7 m), looking at it past the sample models
(`1119 1355.9 -431 -1.55 -0.1`); open view toward the summit
`1119 1356 -431 -1.55 -0.02`; full-ground view `1119 1355.9 -431 -1.55
-0.25`; LOD transitions from above `1119 1420 -431 -1.55 -0.6`; high
overview (3000 m above the ground) `1119 4354 -431 -1.55 -0.35`; across
the crop's east edge into the mirrored terrain `6500 3500 0 1.57 -0.6`;
sunset, long ridge shadows across the valleys, `1119 1500 -431 3.14 -0.15
--sun 0.9 0.05 -0.4`; far horizon from the summit `-359 1408.7 -465 1.57
0`; float precision far out, at the crop's corner (ground 1286.5 m),
`7000 1288.2 7000 -1.55 -0.25` (compare its `--camera-velocity 5 0 0`
Laplacian with the still's). Placed forests (seed 1, all of these need `--trees`): forest edge
`600 1205.6 -400 -1.55 0.02`; forest interior `85 1158.6 -53 -1.55
0.25`; forest overview `700 1450 -400 -1.55 -0.5`;
canopy from 40 m above `85 1200 -53 -1.55 -1.2`; a
placed moss rock close up `1944.3 953.4 -1923.9 -1.55 -0.4`; trees on
the summit ridge at ~1.5 km: the open view toward the summit.
`--trees` brings the trees back; by default they are hidden (no tree
prototypes loaded, no forest or lone-tree layers, no forest floor in the
terrain material, no tree models in `--scatter`), until they are textured
and keep their coverage (`docs/backlog.md`). With `--trees` the Megascans
Trees cooked from Unreal (`assets/source/megascans/<species>/SM_*`,
docs/assets.md) are used when present: beech, hornbeam and alder forests and
lone trees, saplings under the canopy (layer 12), every cooked
variant; startup prints `Megascans Trees: F forest, L lone, S sapling
prototypes`. Without them, the Megaplants.
`--tree-palette NAME|none` (default light1) loads those trees from
`assets/source/megascans/<species>-NAME/` instead: the same trees cooked
with a retinted leaf atlas (`tools/unreal/cook_palette.sh`, docs/assets.md):
`chlorophyll1` every variant, `light1` the working look's (brighter leaves
on the dome picks, the rest chlorophyll1), `light1-bark1` light1 plus
the bark and twig palette and the Unreal MI roughness remap (decisions.md
"Foliage and bark specular response", "Tree palette: bark brighter, MI
roughness remap"), `light1-energy1` the same with leaves of measured
energy (reflectance about 0.12 in G instead of 0.047, transmission 1.1x
that; decisions.md "Leaf energy"), `energy2a` / `energy2b` (every variant:
muted leaves at rho_G 0.074 / 0.092, a yellower transmission, the bark's
own roughness and AO at 4096; decisions.md "Leaf energy"), `light2`
(light1's leaf colours, chroma trimmed, with the MI roughness, the bark
fix, brown twigs and a transmission tint; others `chlorophyll2`) and
`energy2c` (every variant, rho_G 0.060, cool hue). A variant missing there loads
its original cook, with one warning; a named palette with no
`<species>-NAME/` directory at all is an error; `none` loads the original cooks
(main's leaf colours before 2026-11-28).
`--plant FILE.gltf` (under `assets/`) stands in for every tree, to look at any plant in the
forest's light and wind; with `--plant-variants` each of the file's draw items is a plant.
`--forest-picks all|open|domes` (default all; `domes` in `--look clearings`): which Megascans variants
make the forest. `all`: every forest-grown variant at a 6 m footprint
(poles among broad crowns); `open`: the broad, round-crowned variants
(beech Field_01 + Forest_03, hornbeam Field_01 + Forest_02, alder Field_02
+ Field_01) at 9 m, so crowns meet; `domes`: only the closed dome crowns
(beech Field_01, hornbeam Field_01, alder Field_02 + Field_01) at 9 m. Lone
trees and saplings are unchanged. A species with none of its picks cooked
is left out with a warning; with no pick cooked at all the forest falls
back to the Megaplants, as without the Megascans Trees.
`--forest-rule real|clearings` (default real): where the forest layer grows.
`real` follows the Napf's canopy (`forestRule`, scored by `--score-forest`);
`clearings` is the reference frames' pasture landscape: meadows opened by
700 m mask noise on ground gentler than 35 degrees (`DensityRule::maskSlopeMaxDeg`,
the slope measured over 24 m, `DensityRule::slopeSpanM`, so the 0.5 m relief patch
and the 2 m Napf open alike: 40 % and 54 % of cells)
and on wet valley floors (wetness index above 8-10), wood on everything steeper;
saplings, grass and the forest floor follow it as they follow the real
forest, and the lone trees become the forest's skirt (grouped, in a band just
outside its edge, from the same mask; their parent is the forest without its
wetness factor, so wet valley floors stay open). It needs the terrain's `.geo`:
without one it prints `--forest-rule clearings needs the terrain's .geo; using
real` and places the real forest. `--score-forest FILE` (a canopy truth,
`tools/canopy-truth.py`; needs the `.geo`) scores the chosen rule on the terrain, prints
`Forest score: kappa K, precision P, recall R, F1 F ...` and exits.
`--look clearings` is the look lane's candidate (2026-12-02) in one flag:
`--forest-rule clearings --haze clean
--effects cloud-shadow=0.6,cloud-footprint=1 --sward-tint 2.4 1.9 0.8 --voxel-crown-light on --forest-picks domes
--shade-light on --voxel-leaf-ambient crown` (the last three since the evening of 2026-12-02; the grade
is the game's own since 2026-12-22; the forest is the closed dome crowns, decisions.md "Clearings forest:
dome picks"). Not set by the preset but following from its flags: the clearings rule
(also as plain `--forest-rule clearings`) makes the hawkbit (yellow flower) patches larger and
more frequent (mask 1/30 m, threshold 0.35) and orange-yellow (tint 1.3 1.0 0.35 instead of
1.1 1.0 0.6), has the meadow layers read the slope over the forest rule's 24 m and, with
`--trees --ground-cover on`, mottles the sward's colour (lusher hollows, drier rises, 8-25 m patches,
`TerrainMaterial::swardMottle` 1); and with `--trees` any `--sward-tint` other than 1 1 1
(the preset's included) holds on the sward only from 400 m out, back to the blade-matched
colour by 100 m (`swardNearScale` = 1 / tint, `swardFarDistance` 400), so it brightens the
meadow seen from afar but not the sward near the walker (the grass ground layer under the
blades keeps the tint at every distance). Without `--trees` there is no mottle and no ramp: the
sward tint holds at every distance. It sets them where it
stands, so flags after it win; an `--effects` after it replaces the preset's
effects (add `cloud-shadow=0.6` to keep it). The default stays the real forest
and main's look; the route and the named views are defined on the real forest.
Fly it: `flock /tmp/meridian-gpu.lock ./build-release/game/game --trees --look clearings`.
`--look clearings-shade` is the same preset with the shade lane's pick of 2026-12-02 (decisions.md
"Clearings shade pick"): the grade `tools/grades/clearings-shade-c12-2026-12-02.json` (the clearings
grade with contrast 1.2) and `aerial-distance=0.5` in its effects. `--look clearings` is unchanged.
`--forest-footprint M` (1..64) overrides the forest layer's spacing at full density
(default: the picks' own, 6 m for `all`, 9 m for `open`/`domes`).
`--rocks on|off` (default off): the rock, cliff and scree placement layers; the
terrain's own rock material stays either way. `--ground-cover on|off` (default
off): the grass mat, seed-head tufts, flowers, clover and ferns (saplings stay with
the trees). Off, the meadow is the sward alone from the camera out
(`Sward::fullDistance` 0; the grass mat stays as a layer that places nothing, so
the sward still follows its density), without the clearings' mottle, and the grass
tint defaults to the mid olive 1.6 2.0 0.75 (a `--grass-tint` still wins). Both are
off until there are good assets; `--rocks on --ground-cover on` is the old look.
With no blades a `--sward-tint` (the clearings preset's included) still holds only
from 400 m out and hands back to the blade-matched colour by 100 m.
`--grass-trunk off|on` (default off; needs `--trees`): the forest path and floor
start under closed canopy (forest density 0.4-0.6 and 0.6-0.85 instead of 0-0.2 and
0.2-0.6), and the open meadow layers (the sward's grass mat among them) thin from
forest density 0.4 to 0.7 instead of 0.2 to 0.6, so lone and edge trees stand in
grass to the trunk. `--grass-banks off|on` (default off): the grass mat, so the
sward, holds on slopes up to where the ground turns to rock (48 degrees,
`kRockNormalY`) instead of 35, so cut banks and gully walls stay green.
`--grass off|blades` (default off): the ground-cover generator (spec
`docs/history/designs/2026-12-03-ground-cover-generator.md`): curved grass
blades generated on the GPU every frame in nested patch grids around the camera
(0.375 m patches to 12 m, doubling per level to 192 m), wherever the sward grows
(its density bake; without placement, ground under ~35 degrees); far out the blades
converge to the sward and sink into it, so the field has no visible end. The flag
also gives the sward the blades' green (halfway between the olive sward-only tint
and the scanned grass's, unless `--grass-tint` is given) and a grass grain
(`TerrainMaterial::swardGrain`, decisions.md "Sward grain"). No placement, no
instance ids, no shadow casting; the blades sway in the wind. Costs about
1.2 ms at the start view (blades 0.33 ms, the grain ~0.9 ms in `scene
terrain`). `--effects grass=0` hides the blades per view
(the sward keeps the flag's tint and grain), for on/off pairs.
`--grass-tint R G B` (each 0..4) replaces the grass tint (default 1.15 1.9 0.95; linear
multipliers on the scanned grass albedo, the blades clamp each channel at 2):
the blades, the far sward and the grass ground layer follow it.
`--sward-tint R G B` (each 0..4, default 1 1 1) multiplies only the far meadow's colour
(the sward past the blades and the grass ground layer), not the blades; with `--trees`
the sward's part fully from 400 m out and not within 100 m (`--look clearings` above).
`--lone-tree PATH X Z` (test view): one model from `assets/` (e.g.
`source/megascans/europeanhornbeam/SM_EuropeanHornbeam_Field_01/SM_EuropeanHornbeam_Field_01.gltf`)
on the ground at (X, Z), unrotated at scale 1, 5 cm into the soil; with
`--placement off` nothing else stands near it (a single crown's
triangle/voxel switch, `--voxel-lod off` for triangles only).
Clouds (layer 1.7-4.8 km above sea level, cirrus sheet at 9 km): beside
the Chlorophyll frames: fair from 1500 m `1119 1500 -431 -1.55 0.05`, cirrus `1119 1356 -431 0
0.5`, stratocumulus the fair view with `--weather broken`, overcast
`1119 1356 -431 -1.55 0.25 --weather overcast`; fair cumulus from the
ground `1119 1355.9 -431 -1.55 0.15`; above the layer `1119 6500 -431
-1.55 -0.25` (pitch -0.1 looks across the weather map's 30 km edge);
inside the layer (half-resolution march) `1119 3200 -431 -1.55 0`; the
summit silhouette against clouds `1119 1356 -431 -1.55 0.03`; look
development (each has a photo in `assets/reference/clouds/`, git-ignored): midday from the ground looking
up `1119 1356 -431 -1.55 0.5 --sun 0.45 0.85 0.25` (cloud1, cloud5), the
same toward the horizon at pitch 0.1 (cloud3, cloud4), sunset from above
the layer `1119 5500 -431 -1.55 -0.2 --sun -0.998 0.05 0.03 --weather
broken` (cloud2);
the script also captures `.pfm`s with clouds on and off and prints the
sunlit tops and the bases over the clear sky behind them, the cover, the
spread of the bases and the shading contrast, and the same measured on
the photos (display-referred, so compare the capture's image line); dusk
clouds `1119 1355.9 -431 -1.55 0.15 --sun -0.7 0.035 0.7` (sun 2 deg up;
`-0.05` for just below the horizon). Cloud motion checks (Laplacian vs
the still, and vs `--clouds off`): fast turn, the fair view with
`--camera-yaw-rate 1`; toward the layer `1119 1900 -431 -1.55 0.1
--camera-velocity -60 20 0`; across the base (quarter -> half switch at
2550 m, base 2800 m) `1119 2950 -431 -1.55 0.1 --camera-velocity -30 250
0` (with `--capture-sequence 2` for the sequence); summit silhouette
with clouds drifting across the view `1119 1356 -431 2.5 0.12
--time-scale 1.5` (~10 m/s, 80% lateral; still: `--time-scale 0`;
Laplacian on the crop `1000x340+900+560`, since whole frames are
dominated by terrain); strafing past the marble wall's top
`1119 1356 -431 -1.55 0.03 --time-scale 1.5 --camera-velocity 0 0 10`.
`--scatter N` places N random Poly Haven models and imported Megaplants
trees within 150 m of the start (fixed seed; loading 21 models, 14M
triangles, makes Debug startup ~2.5 min); over the scatter:
`1119 1362 -431 -1.55 -0.25`; a 27 m beech (with `--scatter 100`):
`1115.47 1366.85 -429.72 1.223 0`. Missing models drop out of the pick,
so without the Megaplants trees the same seed places different content
and these views differ.
The game places rocks over the whole Napf at load (`placeScenery` in
world.cpp; 21281 on steep ground, 124776 scree along rockfall runouts),
poppies, goldenrod and ferns (~200k together; ferns ~46k under the forest
with `--trees`), streamed meadow layers around the camera (a short grass mat,
seed-head tufts in patches, hawkbit drifts (grasses and hawkbit graded
by `Prototype::tint`), clover: ring ~6.8M slots,
~2.2M live; building their dense dither patterns adds ~10 s to Release
and ~59 s to Debug startup on the first run only: the patterns are cached,
see CLAUDE.md Gotchas), plus forests, lone trees and saplings with `--trees`
(~3.4M instances, ~1.9M with `--forest-picks open`; all of these are causal layers on the `.geo` channels), which loads the rocks (and with `--trees` the
trees) as prototypes: Debug startup
~95 s, Release ~18 s. `--terrain FILE` loads another heightfield instead of `assets/terrain/napf.height` (e.g. the relief patch). `--placement off` skips it (Release ~11 s:
heightfield pyramid, normal map and transcoding the terrain's 4K
textures, ~8.7 s of it); use it for captures that
don't need placement. `--streamed off` drops only the streamed meadow layers
(grass mat, tufts, hawkbit, clover; not in the TLAS), so a raster capture
shows what `--reference` traces; the static table and its hash are unchanged. Debug runs print `placement check:` (GPU table vs
the CPU reference, must be 0 mismatches), `stream check:` (every
regenerated streamed cell vs the CPU reference, must be 0 mismatches) and
`placement hash 0x...` of the static table (0x07e033157372f778 for seed 1 without
trees, 0x043a8db5c3cf4a2d with `--trees` (measured 2026-11-28, the same with `--tree-palette none`: the hash covers the instance and cell bytes, which a leaf palette cannot change; it moves with `--forest-picks`; the previously documented 0x5353fab653ec154d was stale, recorded by 2026-11-24, changed by later placement work, exact commit unknown), both with `napf.geo` cooked, and the 30 traced Megascans Trees variants (alder, beech, hornbeam) cooked (docs/assets.md), every asset present). Capture runs print `streamed: L layers,
window WxW, ring C slots, N live`. Loading
placement also prints `TLAS:` (records, sizes, build ms, prototype BLAS
before and after compaction, cell margin, then VMA's blocks on the
device-local heaps and, in brackets, on all heaps including system
memory, now and at the peak while models loaded); without `--shadows rt` or
`--reference` nothing is ray traced, no TLAS or BLAS is built and it
prints `TLAS: off (no ray-traced mode)` with the cell margin and the same
memory figures. The far field's line gives the same pair at its peak.
Every run prints `Loaded: resident N MiB device memory allocated (all heaps
M MiB)` once at the first draw, after everything loaded: the VRAM gate's
resident figure. `--far-field off` draws
every tree as clusters instead of distant forest cells as voxels (A/B).
`--visibility off|on` (default off; spec
`2026-11-27-visibility-buffer-design.md`, plan stages 2-3): the cluster lists
and the voxel quads draw depth and a visibility id (scene attachment 7,
RG32UI, +28 MiB at 1440p) instead of shading, and one resolve shades each
pixel; the masked lists are drawn once, with the alpha test (no depth
pre-pass, no depth-EQUAL pass); terrain and the far field stay forward and
write id 0. A launch flag (it recreates the
targets); debug views use the forward debug set as before. Capture runs print
`resolve: N pixels, M clamped > 1e-3` per view (counters reset when a view starts, sampled every
16th frame): pixels whose barycentrics needed clamping, the resolve against the rasterizer.
`--voxel-lod on|off|near` (default on): the voxel levels of tree models' cluster
DAGs (spec `archive/specs/2026-11-24-dag-voxel-foliage-design.md`; models with a foliage
mesh over 4 m tall) replace their triangles where the LOD cut picks them,
rasterized as ~1 px quads (architecture.md, Frame); off keeps the triangles
at every distance in every view, cascades included (A/B; slower: the
traversal visits every level, and the cull lists overflow at most views, so
off drops entries: not a clean reference). near is the reference for the
voxels' look: `--voxel-near 150`, so the light is the default's and only
the main view's geometry changes (0 dropped at the voxel-look stops).
`--voxel-near M` (default 0): with voxel LOD on, the main view keeps the
triangles of every instance whose origin is within M meters of the camera
(`Renderer::setVoxelNear`, common.glsl `voxelLodAt`; CPU reference
`voxelsAt` and `selectClustersBvh(..., voxels)`); beyond M the LOD cut picks
voxels by projected size as before; the cascades keep their voxel casters.
`--voxel-fine M` (default 0 = off): within M meters of the camera an instance's
voxel levels give way at 1 pixel per voxel edge instead of `kVoxelPixels` (2),
rising linearly to 2 at 2M (common.glsl `voxelPixelsAt`, CPU `voxelPixelsAt`;
main view only, the cascades keep 2). At 2 the first voxel level (made from
the triangles, about 1 px at the switch) almost never draws and the next,
about 2 px, appears at the switch; at 1 the first level draws there, as in
Nanite (decisions.md "Voxel fine switch").
`--voxel-leaf-ambient cooked|crown` (default cooked): the canopy term of leaf
voxels' ambient (lighting.glsl `setLeafLight`). `cooked`: the model's optical
depths up and sideways (voxel_shading.glsl). `crown`: near the switch, the crown
ellipsoid's sky visibility the triangle leaves use (crown.glsl `crownVisibility`),
fading back to the cooked depths with the crown fill's footprint weight (0 up to
~68 m, full from ~270 m: `crownFootprintWeight`), so the voxels take over the
triangles' ambient at the switch (decisions.md "Voxel leaf ambient from the
crown ellipsoid").
`--voxel-coverage hash|area-pixel-phase` (default area-pixel-phase; spec
`2026-11-26-voxel-leaf-coverage-design.md`): how the main view draws a voxel
of coverage f (voxel_shape.h `VoxelCoverage`, voxel_lod.glsl).
area-pixel-phase: a leaf voxel's quad shrinks to area f but never under one
pixel (a = 1 / q for a full quad of q pixels, at most 1) and draws on
floor(P p) of the P jitter phases (p = f / a), one more with chance the
fractional part of P p by its hash, placed at a stable-hash point inside
the full quad; wood draws whole quads by the hash (chance f, always at
f >= 0.5). hash (A/B, main's rule): every voxel draws its whole quad with
chance f, wood also always at f >= 0.5. The cascades always take hash.
`--foliage-specular-aa off|on|neighbours` (default on; `off` for A/B): leaves widen
their specular lobe by the normal variation a pixel covers (lighting.glsl
`specularAaRoughness`, Tokuyoshi-Kaplanyan): triangle leaves by the shading
normal's screen derivatives, voxels by `kVoxelNeighbourNormalChange` over
the voxel's size in pixels (voxel_instance.frag).
`neighbours` (also a view option) adds, with `--visibility on`, a normal
change of 1 (`kLeafNeighbourNormalChange`) times, on each axis, the share
of the two neighbouring pixels that hold another surface
(visibility_resolve.frag `anotherSurface`: a voxel, nothing, another
instance or mesh, or a triangle of the same mesh, in any cluster, that
shares no vertex with this one; a card's other half is the same leaf;
both neighbours, so the result does not depend on the 2x2 quad's parity):
neighbouring leaves face every way, which one triangle's derivatives never
see, so leaves a few pixels across stop sparkling at the voxel switch.
Without the visibility buffer it acts as `on`.
`--sky-reflection mix|filtered|horizon|filtered-horizon` (default mix):
the sharp sky in the ambient reflection. `mix` blends it with the probes'
rough irradiance by alpha (perceptual roughness 0.6 still mirrors 64 %
sharp sky); `filtered` fades the sharp sky out over roughness 0.3-0.4
(Unreal's reflection roughness cut-off), so rough bark and leaves reflect
only the filtered irradiance (lighting.glsl `addAmbientLight`;
decisions.md "Foliage and bark specular response"). `horizon` (alone or
with `filtered`) also occludes the ambient reflection by (1 + R . Ng)^2,
Ng the mesh's interpolated normal, where a normal map tilts R below the
surface: bark crack walls stop mirroring the sky (Filament's horizon
specular occlusion; on triangle meshes; elsewhere Ng = N, so only where N
faces away from the viewer (grazing terrain) does it change anything;
decisions.md "Horizon specular occlusion").
`--foliage-roughness-floor R` (default 0, off; 0.6 = measured beech
leaves): materials with diffuse transmission and the voxels of leaf meshes
shade with at least perceptual roughness R (the path tracer too; it has no
sky reflection mix, so `--sky-reflection` does not apply to it). The
beech leaf atlas's median is 0.21,
which makes sunlit leaves white glints (decisions.md "Foliage and bark
specular response").
`--crown-fill off|on` (default on; `off` for A/B): sun light scattered
between a crown's leaves, added to leaf voxels only as a diffuse fill that
falls off with the crown's optical depth toward the sun (lighting.glsl
`addCrownFill`: strongest next to the sunlit surface, times the sun that
reaches the voxel), weighted by the cascades' filter footprint at the voxel
(0 up to ~68 m, past the triangle/voxel switch; full from ~270 m:
`crownFillWeight`). Triangle leaves get none (their shaders are main's).
The fill alone is capped at the leaf's reflected share of the sun, so a lit
voxel gets up to ~2x its direct reflection in green; `kCrownFillStrength`
2.0 was fitted to the path tracer's whole missing ambient and so also stands
in for missing sky light, which vanishes with the sun in cloud or hill
shadow (decisions.md "Crown fill").
`--voxel-crown-light off|on` (default off, on in `--look clearings`; decisions.md "Voxel crown light"): `on`
sets `--crown-fill on` and a leaf-voxel sun self-shadow of strength 0.5: the sun
(and so the crown fill, which follows the voxel's own sun) is scaled by
exp(-K x the model's optical depth toward the sun from the voxel,
`voxelBoxDepth` of the cooked 6-axis depths), weighted in by the same cascade
footprint as the crown fill (0 to ~68 m, full past ~270 m): crowns at distance
get a lit top, a dark flank and a dark inside. `--voxel-self-shadow K` (default
0, range 0..4) sets the strength alone, for A/B; flags after `--voxel-crown-light` win;
`--voxel-crown-light off` sets the self-shadow to 0 and leaves the crown fill as it was set.
`--shade-light off|on` (default off; also per view as `--effects shade-light=1`, the
two OR'd): the light the shade is missing (lane shade, 2026-12-02; decisions.md
"Shade light"). So far: the sward's sky no longer takes the blades' mean loss
on top of the canopy light (surface.glsl `applySward`), which lifts the sky on
the meadow, and so tree shadows on it, ~2.5x. And the crown fill on voxel crowns no longer takes the
voxel self-shadow on its beam (it falls off with depth already): with
`--voxel-crown-light` (in `--look clearings`; without it this part does
nothing), shaded voxel crowns x1.27, the tracer's shortfall there.
`--leaf-light off|on|gi-weighted` (default gi-weighted; `on` and `off` for A/B): leaf triangles and leaf
voxels alike (lighting.glsl `setLeafLight`) keep the sun highlight and the
ambient specular on the face seen as adaxial only, share 0.5 + 0.5 N.y of
the normal toward the viewer (measured tree leaves: the abaxial face is
diffuse); where the crown hides the sky (triangles: the crown sky
visibility; voxels: the model's depth up and sideways, and along R) the leaf
sees its neighbours, omega x the ambient (one scattering), both scaled by the
micro shadow strength. GI off: this replaces the crown occlusion, in every
mode. GI on, `gi-weighted`: the crown factor applies only to the share the
probes leave to the analytic fallback (`sh.gi.remaining`), E = P + r F A
for the front and back ambient diffuse (`leafCanopyIrradiance`), since the
probes already trace the canopy; the specular along R is weighted by the
same share. `on` applies it at full weight to the probes' ambient as well,
so inside the clipmap the crown darkens leaves twice (the look before
2026-12-17).
`--forest-patches off|on` (default off): forest patch proxies (spec
`docs/history/designs/2026-12-02-forest-patch-proxies-design.md`, stage
1). On, `setPlacement` bakes each placement cell's far-layer trees into 4 m
voxel clusters on the world lattice (forest_patch.h; prints `Forest
patches:` with counts, MiB and ms) and the cell cull draws them instead of
the cell's trees where a 4 m voxel projects at most `kVoxelPixels` x
`--lod-error` pixels (3.66 km at 2560x1440), up to the far switch. Main
view only: the cascades and GI are unchanged. `--effects patches=0` (a view
option) draws the trees instead, for an A/B in one launch.
`--effects far-matte=1` (default 0): leaf voxels (trees' and patches') turn
matte from a quarter of the patch switch distance (~0.9 km at 2560x1440) to
it (~3.66 km): roughness up to 0.85 and a fifth of the specular, the
Megaplants far representation's answer, so the trees' far crowns lose the
blue-grey sheen and meet the patches at the switch. The bake is
cached in the placement cache (`forest-patches.bin`, one file, rebuilt when
any input changes).
`--far-shadows tlas|voxel` (default voxel): sun shadow rays from receivers
beyond `kFarShadowDistance` (4 km, lighting.glsl) skip the far-field trees
in the TLAS and read the far shadow map of the bricks instead
(`farfield_shadow.comp`, far_forest.h: 8 m texels, 16-bit depth of the first
0.5-opacity point along the sun, read with a normal offset and a
slope-scaled bias, built on frame 1 and rebuilt a slice per
frame into a second map when the sun turns more than 0.1 degrees; a sun more
than 1 degree off the built map falls back to the per-ray brick march);
`tlas` turns the far shadow map off: with `--shadows rt` every receiver
traces every tree in the TLAS (legacy A/B; also what `--far-field off`
does), in raster mode receivers past 4 km take objects from the cascades
(up to cascade 4's 5.12 km). Raster mode with the far shadow map takes only
the far field past 4 km, no TLAS ray. Debug prints `far shadow map check:` (GPU map vs the CPU
replica) and the first build's ms.
`--gi off|probes|hybrid` (default probes since 2026-11-23; off is the A/B and
the fallback for weaker GPUs, where crown sky visibility is the only canopy
occlusion of ambient): `probes`
lights the ambient term from global-illumination probes (spec
`docs/history/designs/2026-11-20-gi-design.md`): a camera-centred
clipmap (5 levels, 2-32 m columns, 48^2 columns x 8 slices above the
terrain under each column), traced in compute against the heightfield
pyramid (`terrainRayDistance`) and, with `--trees`, the far-field voxels;
ground hits read a ground radiance cache (4 levels of 256^2 texels at 1-8
m, albedo from the rendered image, relit by the sun with terrain, tree and
cloud shadow plus the probes' own irradiance), misses the sky-view LUT + sky
capture. No ray tracing. `hybrid` adds the near field (spec
`docs/history/designs/2026-12-02-ssilvb-near-field-design.md`): a
half-size screen-space visibility bitmask (1.5 m, pass `gi screen` after
contact shadows) whose open share and bent normal gate the probe light and
whose bounce is added, in the next frame's shading (reprojected by each
point's own motion, faded out 60-100 m); it also creates the normal guide.
`--gi-fresh-budget N` (default 0, off): when the
camera's move scrolls more than N fresh probes into the clipmap in one
frame, that frame traces only the fresh probes and the periodic share
waits for the next frame within the budget (its phase stands still), so
motion doesn't stack both traces; after 32 frames over it in a row one
frame is traced as if within it, so a small N at sprint-fly speed cannot
stall the periodic share for a whole flight; past 2N the fresh probes trace 32 of
their 64 rays (decisions.md "GI fresh-probe budget"); a capture with a
budget prints `GI fresh budget N: F frames over it, H of them on the
half-ray pipeline`.
`--shadows raster|rt` (default raster; rt is an A/B, decisions.md): the
sun's visibility of objects
(trees, rocks, plants, models) from the cascaded shadow maps (lighting.glsl
`cascadeVisibility`: 3x3 tent PCF from 4 hardware depth-compare taps
(`shadowSampler`, the cascades' `sampler2DShadow` view of the bindless
table), finest cascade within its radius,
blended into the next over the outer 15%), or `rt` from one TLAS ray per
pixel toward a point on the sun disk (`rt` builds the TLAS and BLAS, which
the raster default doesn't). Either way the terrain march,
cloud shadow, contact shadows and the far path stay. Capture runs print
`sun shadows: N cascade renders, max X ms, S strips` (whole renders;
the slowest shadow pass of the run, the re-render hitch; strips rendered
by scrolling cascades). `--shadow-refresh` re-renders all five
cascades every frame (normally only when the camera or sun moves), to
measure their cost and cull list need in the averaged frames.
`--shadow-scroll on|off` (default off): a moving cascade keeps its texels,
shifted by whole texels through a scratch copy, and renders only the
column and row that enter, culled to them; each axis moves once the
camera passes half the margin along it. Cascades 0-3 scroll (none
without placement, never the far-cells cascade 4). A scrolling cascade
has no draw-distance cut, so kept texels never depend on where they were
rendered from: an instance whose layer has a draw distance casts at any
distance if its bounding radius is at least half a texel of the cascade
(1.2 cm, 4.9 cm, 20 cm, 78 cm), else not at all. Cascades 0-2 keep every
such caster (ferns, goldenrod and poppies now across cascade 2's whole
window); in cascade 3 the cliff, nearly all rocks, about half the scree
and most ferns cast, the smaller plants do not. Their depth box is a halfSize deeper on both
sides; they render whole once the camera drifts that far along the sun
or the box's sunward face falls short of what the camera needs now
(descending). Decisions.md "Sun cascades scroll".
`--cascade-ladder on|off` (default off; spec
`docs/history/designs/2026-12-02-cascade-ladder-design.md`): 8 sun cascades,
radius 20 x 2^i m to 1280 m, then the quad layout's 5120 m, instead of 5 of
20 x 4^i, so shadows step 2x, not 4x, between cascades out to 1280 m. The
cascade past 1280 m casts far cells and never scrolls in both layouts (one
far-cells cascade, so its costly re-render comes as rarely as without the
ladder). On adds three 2048^2 maps (48 MiB), created when turned on; meant
with `--shadow-scroll on`.
`--cascade-blend F` (default 0.15, range 0.05..0.75): the share of each sun
cascade's radius (20, 80, 320, 1280 m) over which it cross-fades into the
next (lighting.glsl `cascadeVisibility`; the voxel sun lookup's offset ramp
at cascade 3 uses the same band). Each cascade's filter is 4x wider in
meters than the one inside it, so with a narrow band shadows snap from soft
to sharp at 80 m and 320 m while flying in; 0.5 spreads the change over
the outer half of each cascade (decisions.md "Cascade blend band").
