# Settings registry and command layer: one engine, two front-ends

Status: step 0 implemented (2026-12-21); steps 1-3 proposed
Revised 2026-12-21 after a review by Gemini Neon. The changes are listed
under "Revisions" at the end.

## Why

The engine is meant to be driven by two kinds of user. One is the person
who owns it, working through a GUI. The other is agents, working through
text. Today neither has a clean way in. Every knob is reached through
hand-written plumbing in `game/src/main.cpp`, so a new technique costs a
flag, a setter call, a `play.sh` line and a `cli.md` paragraph before
anyone can try it.

What that looks like today:

- **Setters and flags.** `Renderer` has 40 `set*` methods (`renderer.h`).
  `parseOptions` (`main.cpp:1114`) reads about 83 flags into `Options`
  (`main.cpp:935`), and `--effects` adds 32 more keys (`parseEffects`,
  `main.cpp:876`). `main()` then copies the options into the renderer one
  call at a time, starting at `main.cpp:1872`.
- **Repeated declarations.** One `Effects` field is written down in up to
  six places. For example, `cloudBaseLight` appears in:
  - the struct (`renderer.h:263`)
  - `parseEffects` (`main.cpp:906`)
  - the grade-file writer and reader (`overlay.cpp:73`, `:113`)
  - the G panel slider (`overlay.cpp:237`)
  - `cli.md`
- **The copies have drifted.** `voxelBrickHiz` (`renderer.h:300`) can only
  be set with `--effects`. It has no slider and no grade-file key, so there
  is no way to save it.
- **Nothing says when a setter may be called, or what it costs.** That
  lives only in comments and in the code behind them:
  - `setRayTracing` throws once anything is placed
    (`renderer_shadows.cpp:29`).
  - `setGiMode` and `enableAlbedoCapture` can wait for the GPU and rebuild
    the swapchain (`ensureDiffuseAlbedo`,
    `renderer_global_illumination.cpp:26`).
  - The same is true of switching a debug view on
    (`updateDebugTargets`, `renderer_debug.cpp:124`).
  - `setShadowMode(Rt)` fails at draw time unless ray tracing was turned
    on before load.

  A GUI or an agent that calls a setter at the wrong time either has no
  effect, stalls without saying why, or breaks.
- **Flags that set several things at once.** `--look clearings`
  (`main.cpp:1319`) sets a grade file, the haze, five effects, three
  renderer modes, the forest picks and a global tint. No one can see or
  change those as individual values.

The goal is that **the GUI and agents are two front-ends over the same
core, and neither can do something the other can't.** Every setting and
every action is declared once in the engine. The editor, the command line,
the JSON files and agent scripts are all generated from that declaration
or routed through it.

The second goal is that **the engine is live**. Changing a lighting value,
an effect or a debug view shows the result on the next frame, with no
restart and no stall. Restarts and stalls are exceptions, and each one has
to give its reason (see "Realtime editing").

## What

There are two pieces, both in the engine, under a new topic folder
`control/` (`engine/include/meridian/control/`, `engine/src/control/`):

1. **The settings registry** (`settings.h`): every tunable value, declared
   once with its metadata.
2. **The command layer** (`commands.h`): every action, as a named command
   with typed arguments and a JSON result.

### 1. The settings registry

#### Settings structs

`Renderer` gains a `struct RendererSettings`. It is plain data, as
`Effects` is today: it holds `Effects` as a member, plus every value the
setters take today.

- **Construction.** `Renderer(Window &, UpscalerProvider *, const
  RendererSettings &)` takes the settings at construction, so that
  rebuild-phase values given at launch (anti-aliasing, the visibility
  buffer, GI targets) build their targets once, not twice. The constructor
  already does this for `AaSettings` (`renderer.h:350`).
- **Changing settings.** `Renderer::setSettings(const RendererSettings &)`
  compares the new values with the current ones and applies only the
  fields that changed, through the existing internal code. When several
  rebuild-phase fields change in one call, the GPU waits once, not once per
  field.
- **Reading settings.** `Renderer::settings()` returns what was asked for.
  `Renderer::effectiveSettings()` returns what is actually in use: when
  DLSS falls back to TAA (`renderer_frame.cpp:704`), the two differ, and
  both the editor and `get` show it.
- **Migration.** The existing setters stay as thin wrappers during the
  migration and are deleted once nothing calls them.

The game has a `GameSettings` struct of its own, made the same way from
`Options`: haze, weather, tree palette, forest picks, time scale, the
grass and sward tints (`gGrassTint` and `gSwardTint`, which are globals
today), and so on.

#### One declaration per setting

Every setting is one entry in a table. Member pointers of different types
can't be passed through one function, so each owner struct gets a small
templated helper. The registry stores type-erased get and set functions,
which lets one table cover both `RendererSettings` and `GameSettings`:

```cpp
// engine/include/meridian/control/settings.h (sketch)
struct Spec {
  std::string_view key, doc;
  Phase phase = Phase::Live;
  std::optional<Range> range;            // numbers: [min, max]
  Validator validate = nullptr;          // e.g. "0 or 0.3..1"
  std::span<const EnumName> names = {};  // enums
  std::span<const std::string_view> legacy = {};  // old flag / effect spellings
};

template <class Owner, class T>
void add(Registry &, Spec, T Owner::*field);
template <class Owner, class Group, class T>
void add(Registry &, Spec, Group Owner::*group, T Group::*field);

// engine/src/control/renderer_settings.cpp
add(r, {.key = "shadows.cascade-blend", .range = Range{0.05f, 0.75f},
        .legacy = kFlag("--cascade-blend"),
        .doc = "Share of each sun cascade's radius over which it "
               "cross-fades into the next, coarser one."},
    &RendererSettings::cascadeBlend);
add(r, {.key = "sky.cloud-base-light", .range = Range{0.0f, 2.0f},
        .legacy = kEffect("cloud-base-light"),
        .doc = "Light deep inside clouds and at their bases; 0 = off."},
    &RendererSettings::effects, &Effects::cloudBaseLight);
```

Each entry has these fields:

- **key**: `<domain>.<name>`. Domains are a fixed list of what a setting
  is about. They are deliberately not code folders, because folders get
  renamed (see `renames-2026-12-03.md`), while a key ends up in presets,
  scripts and reports that have to keep working. The domains are:
  `geometry`, `voxels`, `forest`, `terrain`, `foliage`, `shadows`,
  `lighting`, `gi`, `sky`, `post`, `aa`, `debug`, `game`. A setting is
  named for the code it changes, not for how it looks on screen.
- **type**: bool, int, float, enum, vec3, string or path. Strings and paths
  are needed for the terrain, the tree palette and the weather name.
  Compound values come later, after step 2: the grade's hue bands and
  `Atmosphere`.
- **range / validate**: out-of-range values are an error and are never
  clamped silently. The ranges come from today's parser, not from the
  struct comments. For example, `--cascade-blend` takes 0.05–0.75
  (`main.cpp:1547`), because 0 makes the blend `smoothstep` degenerate. A
  value that allows two separate ranges uses a validator:
  `giCanopyClumping` takes 0, or 0.3–1 (`renderer_frame.cpp:645`).
- **phase**: when a change takes effect (next section).
- **requires**: some settings only work together with others. For example,
  `shadows.mode = rt` requires `geometry.ray-tracing`, which is set at
  load. When the requirement isn't met, the registry refuses the change and
  says why, instead of the renderer throwing at draw time.
- **doc**: one or two sentences, taken from the comment in `renderer.h`.
- **legacy**: the old flag or `--effects` spelling, so `play.sh`, `cli.md`
  examples and report repro lines keep working during the migration.

Enums register their names once. The CLI, JSON and the panel's combo box
all use those same names.

#### Phases

| Phase | Meaning | Today's members |
|---|---|---|
| `Live` | Takes effect on the next frame, with no stall. | every `Effects` field; `cascadeBlend`, `voxelFine`, `skyReflection`, `leafLight`, `lodErrorPixels`, `foliageRoughnessFloor`, `crownFill`. Also `cascadeLadder` and `shadowScroll`: they create the maps they are missing without waiting for the GPU, which relies on the bindless table's update-after-bind flag (`renderer_shadows.cpp:69`, `renderer_setup.cpp:874`). Step 0 must confirm this on the GPU. |
| `Rebuild` | Waits for the GPU to go idle, recreates targets or pipelines, and resets temporal history. Applied between frames. | `visibilityBuffer`; anti-aliasing; `giMode` and `albedoCapture` (only when the targets they need are missing); `debugView` and `debugFilter` (debug targets and pipelines). In the editor, `giMode`, `debugView` and `debugFilter` are made Live by creating their targets up front (see "Realtime editing"). |
| `Load` | Only takes effect when the scene is built. | `rayTracing`, `forestPatches`, and on the game side: terrain, tree palette, forest picks, forest rule, the placement toggles, the grass and sward tints |

How each phase behaves when a setting is changed:

- **`Rebuild`**: every `Rebuild` change made in one batch (see `set` below)
  costs one GPU wait. The result says `rebuilt` and names what was reset.
- **`Load`**: the scene can't be reloaded in place yet. `Renderer` only
  ever adds textures, meshes, materials and instances; it has no way to
  remove them, and `setRayTracing` refuses once anything is placed.
  Reloading in place is a separate design. Until then:
  - The editor marks the setting with a "restart" badge and offers a
    **Restart with these settings** button. The button saves a snapshot of
    all settings and the camera, then starts the game process again with
    `--settings snapshot.json --camera ...`. A full forest takes about
    18 s to load in Release (`cli.md:552`), so the button applies all
    pending `Load` changes at once.
  - A command that changes a `Load` setting returns an error the caller
    can act on: `load-phase setting: pass it at launch (--set or
    --settings)`.

#### Defaults and layers

The engine's defaults differ from the game's. The engine starts with GI
off, TAA and an identity grade (`renderer_impl.h:197`, `upscaler.h:20`).
The game starts with probe GI, DLSS and `kStartingGrade`.

Engines with console variables handle this with **ordered layers**:

- **Unreal** declares each variable's default in C++. Config files
  (`BaseEngine.ini`, then the project's `DefaultEngine.ini`), scalability
  groups, device profiles, the command line and the console each override
  the previous layer, and the project's file has the last say among the
  files. Its Console Variables Editor shows which layer set each value.
- **CryEngine** runs config files in a fixed order, where later ones win,
  so a designer can change a built-in default without recompiling.

Meridian does the same. Each value is resolved from these layers, last one
wins:

| # | Layer | Where | Read in scripted runs |
|---|---|---|---|
| 1 | engine default | C++, the struct's initialiser | yes |
| 2 | project baseline | `presets/baseline.json`, checked in | yes |
| 3 | user file | `$XDG_CONFIG_HOME/meridian/user.json` (today's `grade.json`) | **no** |
| 4 | presets | `--settings FILE` (repeatable), `--look NAME` | yes |
| 5 | command line | `--set K=V`, legacy flags | yes |
| 6 | live edits | the editor, the console, `set` commands | yes |

The user file sits under presets and the command line, as Unreal's
`GameUserSettings.ini` sits under its command line. Anything given
explicitly at launch beats what was saved locally, which is also how
`grade.json` behaves today (an explicit `--sun`, `--haze`, `--bloom` or
`--effects` wins over the grade file).

What follows from the layers:

- **The engine's defaults stay in code.** The binary always has a complete
  set of values, even with no files present.
- **The game's choices are data.** `presets/baseline.json` holds them, as
  Unreal's `DefaultEngine.ini` does for a project: anyone can edit them,
  agents included, and changes show up in diffs. A missing baseline file is
  an error, not a silent fallback.
- **The user file is for local tuning and is never read in scripted
  runs.** That keeps captures and benchmarks repeatable, the same rule
  `grade.json` follows today.
- **Every value remembers which layer set it.** The inspector shows it
  (for example "baseline", "preset clearings" or "live"), as Unreal's
  editor does, and `get` returns it too.
- **Rebuilt from scratch when a layer changes.** When a layer changes (for
  example, a preset is reloaded), the settings are rebuilt from layer 1 up,
  and the live edits are applied again on top. That way a value removed
  from a file never lingers.
- **Saving writes a diff.** A preset saved from the editor holds only the
  values that differ from the layers below it.
- **Diffs stay readable.** Keys are written in sorted order, so a preset
  that an agent edits or that you save gives a small git diff.
- **`--list-settings` shows the resolution.** It prints the engine default,
  the resolved value and the source layer for every key.

#### What the registry generates

| Front-end | For | What it is |
|---|---|---|
| `--set key=value` (repeatable) | both | Sets any setting at launch. Legacy flags are aliases for it. |
| `--settings FILE.json` (repeatable, later wins) | both | Loads a preset. |
| `--list-settings [--json \| --markdown]` | agents, docs | Every key with its type, range, engine default, resolved value, source layer, phase, requires and doc. |
| Inspector panel (ImGui) | human | Settings grouped by domain, with search, a "changed from baseline" dot, reset per setting, the phase badge, a requested/effective mismatch marker, and undo/redo (a stack of settings snapshots). |
| `cli.md` settings section | both | Generated by `--list-settings --markdown` and checked in, so the doc can't drift from the code. |

Flags that set several things, such as `--look clearings`,
`--look clearings-shade` and `--voxel-lod near`, become **preset files**
in `presets/`. `--look clearings` becomes an alias for
`--settings presets/clearings.json`. Everything such a flag set is then
visible, can be changed one value at a time, and shows up in diffs.

**JSON.** The engine has no JSON library today. `grade.h` scans flat keys
by hand. The plan adds **glaze** (`stephenberry/glaze`), a header-only
library fetched through FetchContent like the other dependencies, pinned to
a release tag (not a system package). It was chosen over nlohmann/json
because it is much faster, and because its compile-time reflection is a
foundation the registry can build on:

- **Reading and writing JSON.** Presets, the stdio JSON lines, `stats`
  results and settings snapshots all go through glaze. A struct such as the
  `stats` result or a command's `Result` is written by reflection, with no
  hand-written key list.
- **A drift check.** A doctest walks every field of `RendererSettings`,
  `Effects` and `GameSettings` using glaze's reflection, and fails when a
  field has no registry entry. This makes the `voxelBrickHiz` kind of drift
  (a field with no slider and no saved key) a test failure, not something
  found months later.
- **Schemas for agents.** Glaze can generate JSON Schema from types. The
  argument types of commands and the `stats` result can then be published
  through `--list-commands --json` as schemas, so an agent knows the exact
  shape of every reply. This is to be confirmed against the pinned glaze
  version in step 1.
- **The registry still holds what reflection can't**: ranges, phases,
  `requires`, docs and legacy spellings. Glaze provides field names and
  types; the registry provides meaning.

**C++23.** Glaze requires C++23 (since its v3). Its CI tests GCC 13+ and
Clang 18+. The engine builds as C++20 today (`engine/CMakeLists.txt:229`).
The machine has GCC 16.2 and Clang 23.1. The plan moves the whole project
to C++23 in one commit at the start of step 0, so there is one standard
everywhere. That commit's gate: a clean build with no new warnings, all
tests passing, and a bit-identical capture at the `play.sh` camera.
Compiling only the glaze file as C++23 was considered and rejected, because
mixing standards inside one target is a trap.

To keep build times down, glaze headers stay out of public headers. They
are included only in `engine/src/control/json_io.cpp` and in the drift
test.

The hand-written grade reader stays until the grade fields move into the
registry in step 2.

### Realtime editing

"Live" is the default phase, and a setting may only be `Rebuild` or `Load`
if its entry says why. Today's code already supports more of this than the
phases suggest:

- **Lighting and the atmosphere are already live.** `draw()` takes
  `Lighting` (the sun, its illuminance and angular size, and the whole
  `Atmosphere`) every frame (`renderer_frame.cpp:1076`). Registering them
  as `lighting.*` and `sky.atmosphere.*` settings makes every one a slider
  with no renderer change.
- **`Effects`, the grade and bloom are already live.** The G panel proves
  it today.
- **Debug views become instant in the editor.** A view's targets are
  created the first time it is switched on, which stalls that frame
  (`updateDebugTargets`, `renderer_debug.cpp:124`). The editor calls
  `keepDebugTargets(true)` at startup, so switching views, solo/hide
  (F8) and `pick` all cost nothing, in exchange for the targets' memory.
  The game and scripts leave it off.
- **GI mode switches become instant in the editor.** The editor creates
  the diffuse-albedo and screen-near targets at startup, so changing
  `giMode` skips its rebuild.
- **Hover shows the pick.** The inspector shows `pick()` for the pixel
  under the mouse (mesh, material, instance) whenever the debug targets are
  kept.
- **Values baked at load become live.** Some look values are baked in at
  load today: the grass and sward tints are globals copied into
  `TerrainMaterial` (`main.cpp:1833`, `:1979`). `setTerrainMaterial` looks
  like it can be called again at runtime (`renderer_resources.cpp:444`).
  Step 2 confirms that, and the tints become `terrain.*` Live settings.
- **More debug views.** Unreal's buffer visualisation shows each surface
  input on its own (base colour, roughness, metallic, normals, AO) plus
  overview modes. Meridian has seven views (`debug_view.h`). The capture
  sources already produce normal/roughness, motion and specular albedo
  (`CaptureSource`), so these are cheap to add as views. They come after
  step 3, each with its own short entry in `debug_view.h`.
- **Shader hot reload** is in the plan as step 1b (below). For trying a
  new technique, it is the biggest gain after live settings.

### 2. The command layer

A command has a name, typed arguments, a one-line help text and a handler.
The handler returns a `Result`, written as one JSON object:
`{"ok": true|false, "message": "...", "data": {...}}`.

The engine registers the renderer's commands, and the game registers its
own (camera, weather, routes, clock).

#### Threading and timing

- **One thread runs commands.** All commands run on the main thread,
  between frames, through one dispatcher.
- **Transports never block the frame.** The stdio transport reads stdin on
  its own thread and pushes each line into a queue. The main loop keeps
  polling window events and keeps drawing while it waits for commands, so
  the window never freezes.
- **Every reply comes after its work is done:**
  - `frames N` replies after the Nth frame has been presented.
  - `capture` replies after the PNG has been written. It saves the next
    frame drawn, which is the frame after the reply to the previous
    command.
  - `stats` first calls `drainStatistics()`, so its numbers are the
    frames drawn so far and not ones from two frames back. This stalls
    until the GPU catches up, and the reply says so. `stats --nowait`
    returns the lagged numbers without the stall.
- **Script and stdio runs are deterministic, as `--frames` runs are
  today:**
  - a fixed time step of 1/60 s;
  - the mouse and keyboard are ignored;
  - no overlay is shown unless the `overlay` command asks for one (the
    overlay is drawn into captures, `renderer.h:411`);
  - no default preset or grade file is loaded; only an explicit
    `--settings` is read;
  - Ray Reconstruction (`--rr on`) is not deterministic (`cli.md:244`),
    and the result says so when it is on.

#### First set of commands

| Command | Does | Backed by |
|---|---|---|
| `help [CMD]`, `--list-commands --json` | lists every command with its arguments and help | dispatcher |
| `set K=V [K=V ...]` | applies all the changes as one batch, with at most one rebuild | `setSettings` |
| `get K [K ...]` | returns requested and effective values | `settings()`, `effectiveSettings()` |
| `preset load FILE`, `preset save FILE` | reads or writes a settings file | registry |
| `camera X Y Z YAW PITCH`, `sun X Y Z` | sets the pose | `--camera`, `--sun` |
| `clock TIME`, `clock freeze`, `clock scale S` | controls the game clock | `--game-time`, F7, `--time-scale` |
| `frames N` | draws N frames | the `--frames` loop |
| `capture PATH [SOURCE]` | saves an image: display, albedo `.pfm`, guides or the other `CaptureSource`s | `requestCapture` |
| `capture-sequence STEM EVERY` | saves numbered frames at an interval | `--capture-sequence` |
| `stats [--nowait]` | returns frame, CPU and GPU ms; per-pass ms; drawn counts; cull drops and cull need (view and each cascade); stream stats; visibility-resolve stats; validation errors. These are the figures `main.cpp`'s end-of-run summary prints today (`main.cpp:2261` on). | the `Renderer` statistics |
| `cut` | drops temporal history | `Renderer::cut` |
| `pick X Y`, `filter STEP` | identifies the mesh at a pixel, then solos or hides it | `pick`, `setDebugFilter`, F8 |
| `debug-view NAME` | switches debug views (Rebuild phase) | `setDebugView` |
| `reference MODE SAMPLES` | runs the reference path tracer and replies when done, with its noise level | `beginReference`, `referenceNoise` |
| `bench SECONDS FILE` | timed benchmark run | `--benchmark` |
| `report` | writes a report bundle; its repro is a settings snapshot plus a camera line | `Report` |

Reports: `report.cpp` keeps its own tables of flags to drop or keep
(`report.cpp:15`). A report bundle includes a full settings snapshot
instead, so those tables can be removed once flags are no longer the way
in.

#### Three ways to send commands

1. **Script file**: `game --script run.txt [--exit]`. The file has one
   command per line and `#` comments. `--capture-views` becomes a script.
2. **stdio JSON lines**: `game --control stdio`. One command per line on
   stdin, one JSON result per line on stdout.
3. **Editor console**: a text box in the GUI that takes the same commands.

The game always opens a window, so a script run shows one. `--windowed`
(1280x720) is the size control for now. Rendering without a window is out
of scope.

#### Every GUI action is logged as a command

Each change made in the GUI is written to the console and to
`meridian-session-<time>.txt` as the command it is equivalent to, for
example `set sky.cloud-base-light=0.8`. A slider is logged once, when it
is released (`ImGui::IsItemDeactivatedAfterEdit`), not on every frame of
the drag.

What you do by hand becomes a script an agent can read, rerun or turn into
a test. What an agent does becomes a script you can open and step through.

A Unix socket that lets an agent attach to an editor you already have
open comes later. It uses the same dispatcher and the same JSON lines.

## Where things go

```
engine/include/meridian/control/
  settings.h        Registry, Spec, Phase, Value, add<>(); parse/format; JSON io
  commands.h        Dispatcher, Command, Result; the stdio reader thread
  inspector.h       the ImGui inspector built from a Registry (optional to link)
engine/src/control/
  settings.cpp, commands.cpp, inspector.cpp
  renderer_settings.cpp   the renderer's entries
  renderer_commands.cpp   the renderer's commands
game/src/
  game_settings.cpp       GameSettings, the game.* entries
  game_commands.cpp       camera, sun, clock, weather, routes
presets/                  baseline.json (layer 2), clearings.json, clearings-shade.json, play.json, ...
```

`parseOptions` shrinks to the flags that are not settings: paths, run
modes and scripts.

## Migration (each step lands on its own and keeps old runs working)

**Step 0: prove the design on six settings**, covering each type, each
phase and one setting the game owns:

| Key | Type | Phase | Why this one |
|---|---|---|---|
| `sky.cloud-base-light` | float, an `Effects` field | Live | It sits in all six places today. |
| `voxels.brick-hiz` | bool, an `Effects` field | Live | Fixes the drift: it gains a slider and a preset key for free. |
| `shadows.cascade-blend` | float, a setter | Live | Its range comes from the parser (0.05–0.75). |
| `lighting.sky-reflection` | enum, a setter | Live | |
| `geometry.visibility-buffer` | bool | Rebuild | Tests the single stall per batch, and construction-time setting. |
| `forest.patches` | bool | Load | Tests the refusal message and the restart snapshot. |

It also brings in the JSON library, the layer stack (every layer but the
user file, which moves over in step 2) and `presets/baseline.json`, written
from today's `Options` defaults so that nothing changes on screen.

Step 0 passes when all of the following hold:

- `--set`, `--settings`, `--list-settings` and the inspector all work.
- The legacy flags still work.
- A capture made with the old flags and one made with `--set` are
  **bit-identical**, at the `play.sh` camera.
- A doctest round-trips every type: parse, format, parse again.
- A doctest checks that out-of-range values and unmet requirements are
  refused.

**Step 1: commands.**
- Build the dispatcher and the stdio reader thread.
- Add `help`, `set`, `get`, `frames`, `capture` and `stats`.
- Add `--script`, `--control stdio` and `--list-commands`.
- Gate: a script that repeats a `play.sh` capture gives a bit-identical
  PNG.

**Step 1b: shader hot reload.** This gets its own short design before any
code. What other engines do, and what this step takes from them:

- **Watch and rebuild.** The Island Vulkan engine watches its shader
  files, recompiles them on change and rebuilds the pipelines that use
  them. Meridian would watch `engine/shaders/**` with inotify and wait
  about 100 ms after the last change before acting, as other hot-reload
  tools do.
- **Recompile with the same tool.** Shaders are recompiled with `glslc`,
  the compiler the build already uses (`engine/CMakeLists.txt:100`), so
  the flags and include paths are identical.
- **Track which pipeline uses which file.** The pipeline builders in
  `vulkan_util` record each pipeline's shader files, including the files
  those include.
- **Keep the last good pipeline when a compile fails.** The compiler error
  is shown in the editor console and returned on stdio, and the frame
  keeps drawing with the old pipeline. A shader typo must never close the
  game.
- **Swap pipelines between frames.** The new pipeline goes in between
  frames, and the old one is destroyed after the frames still in flight
  have finished.
- **Development builds only.** The `reload-shaders` command and the
  automatic watcher exist only in development builds.
- **Out of scope.** Changes to descriptor or push-constant layouts need a
  restart, and the reload says so.

**Step 2: the rest of the settings.**
- Move the rest of `Effects`, then the setters, then the game's settings
  (including the tint globals), then the grade, sun, haze and FOV.
- Check whether `cascadeLadder` and `shadowScroll` really are Live, by
  flipping each one in the middle of a run under the validation layers.
- Turn `--look` and the other flags that set several things into preset
  files.
- Delete `parseEffects`, the effect keys in the grade reader and writer,
  the G panel's Effects section and the flag tables in `report.cpp`.
- Generate the settings section of `cli.md`.
- Switch `play.sh` to `--settings presets/play.json`.

**Step 3: the `editor` executable.**
- A new target linking the engine, with a docked viewport, the inspector
  (with undo and redo), the console, stats, debug views and the restart
  button.
- This needs ImGui's `docking` branch instead of the `v1.93.0` tag.
- `game` keeps the same core, without the editor panels.

**Later, as separate designs**: reloading the scene in place (needs
`Renderer` to support tear-down), more debug views, a socket transport,
compound settings (grade hue bands, `Atmosphere`), and the neural
rendering panel's settings (`nr_panel.cpp`, which talks to an outside
helper process).

## Cost

- **Per frame**: comparing a few hundred bytes of settings. That is
  nothing next to a frame.
- **Rebuild changes**: one GPU idle per batch, the same as today's setters
  that rebuild, but now said out loud in the result.
- **Code**: step 2 deletes more than it adds outside `control/`. That
  includes `parseEffects`, the effect keys in the grade reader and writer,
  the G panel's Effects section, most of `parseOptions` and the
  `report.cpp` tables.
- **Dependency**: one header-only JSON library (glaze), and the move to
  C++23.

## Decided (director, 2026-12-21)

1. **Structs, not closures.** `RendererSettings` and `GameSettings` are
   structs, and the registry stores type-erased accessors into them.
   Structs give comparison, presets, construction-time settings and undo
   for free.
2. **`Load` settings in the editor**: a badge plus "Restart with these
   settings". No automatic reload.
3. **Scripted runs load no implicit presets.** `--script`, `--control`,
   `--capture` and `--benchmark` runs never read a default preset or grade
   file. Only an explicit `--settings` is read.
4. **Keys use domain names, not code folders.**
5. **Settings resolve from layers, the way AAA engines do it.** The
   engine's defaults stay in code. The game's baseline, presets, the
   command line, the user file and live edits are layered on top, as in
   Unreal and CryEngine (see "Defaults and layers").
6. **The JSON library is glaze**, with the project moving to C++23 (see
   "JSON").

## Sources

- Unreal, console variables and where their values come from:
  [Console Variables Reference](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-engine-console-variables-reference),
  [Console Variables in C++](https://dev.epicgames.com/documentation/en-us/unreal-engine/console-variables-cplusplus-in-unreal-engine),
  [Console Variables Editor](https://dev.epicgames.com/documentation/unreal-engine/console-variables-editor?lang=en-US),
  [Scalability and Device Profiles](https://dev.epicgames.com/documentation/en-us/unreal-engine/scalability-and-device-profiles-in-lyra-sample-game-for-unreal-engine),
  [Data-Driven CVars](https://dev.epicgames.com/documentation/unreal-engine/data-driven-cvars-settings-in-the-unreal-engine-project-settings)
- CryEngine, config files run in a fixed order:
  [Console Variables & Config Files](https://www.cryengine.com/docs/static/engines/cryengine-5/categories/23756816/pages/25535264)
- Rebuilding from layers when one changes:
  [game-rules layer stack (gist)](https://gist.github.com/JJL772/d644c402987d26e33bfa231b852ae973)
- Typed config structs read as plain fields:
  [cvars (Rust)](https://docs.rs/crate/cvars/latest)
- Debug views: [Unreal viewport modes](https://dev.epicgames.com/documentation/en-us/unreal-engine/viewport-modes-in-unreal-engine)
- Shader hot reload:
  [Island](https://github.com/tgfrerer/island),
  [VulkanLaunchpad](https://csgit.ucalgary.ca/hhornbec/VulkanLaunchpadFix/-/blob/main/README.md),
  [hoplite hot_shader.rs](https://docs.rs/crate/hoplite/latest/source/src/hot_shader.rs),
  [hot reload write-up](https://altunenes.github.io/posts/hotreload)
- JSON: [glaze](https://github.com/stephenberry/glaze),
  [glaze installation and compilers](https://stephenberry.github.io/glaze/installation),
  [json_performance](https://github.com/stephenberry/json_performance),
  [nlohmann compile-time profile (gist)](https://gist.github.com/vittorioromeo/7a89a1e9af8cb89ee217d4e85be83270)

## Revisions

2026-12-21, after the Gemini Neon review:

- **Counts and line numbers corrected.** 40 setters and about 83 flags,
  not 77 and 176. The earlier counts came from searches that matched too
  much.
- **The cascade-ladder claim was dropped.** It creates its missing maps
  without waiting, and that is safe through update-after-bind, so the
  ladder moved from `Rebuild` to `Live` (still to be confirmed on the
  GPU). `giMode`, `albedoCapture`, `debugView` and `debugFilter` moved to
  `Rebuild`.
- **Ranges come from the parser.** `cascadeBlend` is 0.05–0.75, not
  0–0.75. A validator handles values with two separate ranges.
- **Keys use a fixed list of domains, not code folders.** The first draft
  claimed folder names that `architecture.md` doesn't have.
- **The registry sketch now uses templated helpers.** The single
  designated-initialiser `add()` would not compile with member pointers of
  different types.
- **Added:** a JSON library; construction-time settings; batched `set`;
  requested and effective values; `requires`; the baseline; string and
  path types; preset files for flags that set several things; the stdio
  reader thread; reply timing; determinism rules; `--list-commands`; the
  full `stats` and `capture` lists; undo; logging a slider only when it is
  released.
- **`reload` was replaced** by a restart from a settings snapshot.
  Reloading in place needs `Renderer` to support tear-down, which is a
  separate design.

2026-12-21, realtime editing and research into the open questions:

- **Added "Realtime editing".** Live is the default phase. Lighting and
  the atmosphere become settings; they are already live. The editor keeps
  the debug targets and the GI targets created, so switching debug views,
  solo/hide, pick and GI mode is instant there. The tints baked at load
  become Live once `setTerrainMaterial` is confirmed to work at runtime.
  More debug views, after Unreal's buffer visualisation.
- **Shader hot reload moved from "later" to step 1b**, following what
  other engines do: watch with a short wait, recompile with `glslc`,
  keep the last good pipeline, swap between frames.
- **Settings now resolve from ordered layers**, as in Unreal and
  CryEngine: engine defaults in code, a checked-in project baseline,
  presets, the command line, a user file and live edits. Each value
  remembers its source, and the user file is never read in scripted runs.
  This answers the baseline question.
- **The JSON library is nlohmann/json**, included by one file only. Glaze
  stays possible (the engine builds as C++20).
- **Added a "Sources" section.**

2026-12-21, the director's decisions:

- **Layered settings confirmed.**
- **JSON switched to glaze**, for its speed and its reflection. Glaze
  needs C++23, so the project moves to C++23 at the start of step 0.
  Glaze's reflection also gives a doctest that fails when a settings field
  has no registry entry, and JSON Schemas for agents (to be confirmed
  against the pinned version).

2026-12-21, step 0 implemented:

- **What landed:**
  - the registry, layer stack, glaze JSON io and inspector in
    `engine/control/`;
  - `RendererSettings` with `Renderer::setSettings`/`settings()`;
  - the six settings, `presets/baseline.json` (empty: today's defaults);
  - `--set`, `--settings`, `--list-settings`, and the F2 inspector with
    `--overlay settings`;
  - the doctests, including the glaze drift check.
- **Gates:**
  - captures with the old flags, with `--set` and with a preset file all
    match the C++20 build exactly (0.0000/255) at the start and sky views;
  - live and rebuild edits made mid-run (`--set-at`), including the
    visibility buffer switched on and off, run clean in Debug under
    validation and sanitizers.
- **Added beyond the plan**: `--set-at FRAME KEY=VALUE`, a live edit after
  a frame, so capture runs can test what the inspector does until
  `--script` (step 1) replaces it.
- **Not yet, and why:**
  - **Construction-time settings**: the visibility buffer still rebuilds
    its targets once after the renderer is made, as it did before. This
    costs one rebuild at startup and changes nothing on screen.
  - **`requires`**: none of the six settings needs it yet.
  - **The user-file layer**: it waits for the grade file's move in step 2.
  - **A game-owned setting**: there is none among the six yet.
- **The three bit-identical claims are measured against a noise floor.**
  Default launches of the same binary differed by up to 0.54/255 from one
  launch to the next at these views, so a 0.13 that showed up once in a
  default run is that noise, not a change. The flag runs, the `--set` runs
  and the preset runs matched exactly.

2026-12-21, the editor (step 3, pulled forward at the director's request,
"a proper game-engine-like interface"):

- **What landed:**
  - `engine/editor/`: a shell with a menu bar, toolbar, status bar, and a
    dockspace whose centre passes through to the 3D view, plus panels
    docked around it;
  - engine panels: console, stats, debug views and the selection;
  - game panels: settings, grade, camera, world;
  - right-mouse fly and left-click select;
  - a minimal command dispatcher (`control/commands.h`, part of step 1)
    that the console, menus and toolbar all go through;
  - ImGui moved to its `v1.93.0-docking` tag.
- **Deviations from the plan:**
  - **An editor mode of the game binary (F1), not a separate `editor`
    executable.** Splitting `main.cpp` into a library both could link is
    its own piece of work; the panels are already split between the engine
    (reusable) and the game.
  - **The view is the whole frame showing through the dockspace's centre,
    not a viewport panel.** A panel would need the renderer to draw into an
    image at the panel's size that ImGui can show; the 3D image still spans
    the window behind the panels.
  - **Debug views do not switch instantly.** Keeping the debug targets
    turns the visibility buffer path off (`visibilityActive`), so the editor
    keeps them only for the frame of a click (a selection), as F8 does.
- **Fixed on the way:** the overlay now scales to the swapchain
  (`beginOverlay`). GLFW can report the window's tiled size while the
  swapchain is the monitor mode, which drew the UI over only part of the
  image.
- **Gates:**
  - plain captures (no editor) match the C++20 build exactly;
  - a Debug run with the editor drawn, a selection, a debug view, and the
    visibility buffer switched on and off has 0 validation errors and no
    sanitizer reports;
  - command tests cover set (all or nothing, staging), get, reset, list and
    help.

2026-12-21, after a Gemini Neon review of the implementation (all findings
checked against the code before fixing):

- **Fixed:**
  - File > Report bundle did nothing: F6 overwrote the request every frame.
  - Esc in a text field could close the game: it is now edge-triggered and
    ignored while typing or while a popup is open. F-keys are ignored
    while typing, too.
  - Flying with the right mouse typed into the focused console: entering
    fly now clears ImGui's focus.
  - `--overlay settings` started with the cursor captured.
  - The inspector could throw on an out-of-range int or a non-finite drag:
    ints are clamped, and refused values are dropped.
  - A preset's int could hit undefined behaviour (a cast before the range
    check).
  - G panel effect edits applied settings inside the ImGui frame: they now
    wait for the frame boundary.
  - Click-to-pixel mapping could be off on a resize frame: it now uses
    fractions of the display.
  - **Restart:**
    - it ran `execv` from inside a frame: `run()` now returns, everything
      shuts down, and `main` restarts;
    - after a rebuild it now starts the new binary at the same path;
    - it drops `--editor-command` and `--set-at`, so they don't redo
      themselves over the edits;
    - it keeps `--editor`;
    - load-preset no longer stages load-phase values equal to the running
      ones.
  - The grade file's `effectCloudBaseLight` is read and written again, and
    feeds the user layer.
  - A later `--effects` or `--look` resets the registered effect keys again,
    and `--effects` bools take any number again.
  - Report repro lines carry the live edits and drop the editor flags.
  - The inspector's reset logs `reset KEY`.
  - The Details panel and the View menu run commands (new `filter`), so
    their actions log and replay.
  - Commands take double quotes.
- **Kept as is:**
  - `load-preset` merges into the live layer (it means "apply these values
    now"), so a key from an earlier preset stays until reset.
  - The G panel's Save writes the cloud base light the file was loaded
    with, not an inspector edit; both move with the grade file in step 2.
