# The editor, after Unreal: what to take and in what order

Status: proposed (2026-12-21), for the director to choose from

## Why

The first editor (`engine/editor/`, F1) works, but it does not read as a
professional tool. Using it, the director said it "doesn't look good" and
asked for an approach closer to Unreal's. Clicking in the view also froze
for seconds; that is fixed separately (commit 57a9868f: the scene
pipelines were recompiled twice per click, 5.0 s and 2.7 s; now 69 ms and
0.7 ms).

What makes the current editor look amateur, compared with Unreal:

- **The 3D view is not a panel.** The scene renders across the whole
  window and shows through the middle of the dockspace, so the panels
  cover the image, its aspect ratio ignores the panels, and no toolbar
  belongs to the view.
- **ImGui's default bitmap font, and text-only buttons.** No icons,
  nothing grouped.
- **Settings rows put the value first and the name after it** (ImGui's
  default). Unreal's Details panel is a two-column grid (name | value)
  with categories and a reset arrow on values that differ from the
  default.
- **No sense of a world.** Settings are a flat list by domain, where
  Unreal shows things the user thinks in: a sun, a sky, clouds, a post
  process volume, a landscape, foliage.
- **Esc quits the game from the editor**, and there is no Play/Stop.

## How Unreal's editor is laid out (what is relevant here)

From Epic's documentation (sources at the end):

- **Level Viewport.** It is a panel. A **viewport toolbar** sits on top
  of it, with five groups:
  - transform and snapping;
  - camera;
  - **view modes and show flags**;
  - performance and scalability;
  - viewport options.

  Within that toolbar:
  - **View modes** (Lit, Unlit, lighting only, buffer visualisation)
    apply to that viewport only.
  - **Show flags** turn features on and off: particles, single post
    process effects, and so on.
  - **Game View** (G) hides every editor-only element.
  - **Realtime** (Ctrl+R) stops redrawing when nothing moves.

  To fly, you hold a mouse button and use the scroll wheel for camera
  speed.
- **Outliner.** A tree of everything in the level, top right.
- **Details.** Below the Outliner: the selected object's properties by
  category. A reset-to-default arrow appears on any value that differs
  from its default. Advanced properties are folded away.
- **Main toolbar.** Save, Play, Simulate, Build, and platforms.
- **Bottom toolbar.** The console command line, the Output Log, and
  source control.
- **Console variables and stats.**
  - Every engine setting is a CVar: default in code, then ini files, then
    scalability and device profiles, then the command line, then the
    console. The Console Variables editor shows which layer set each value.
  - `stat unit` shows frame, game, draw and GPU times; `stat gpu` shows a
    flat per-category GPU view. `ProfileGPU` takes a one-frame
    hierarchical capture. Unreal Insights is the deep timeline profiler.
- **Remote Control API.** External tools drive the running editor. They
  send JSON over HTTP (port 30010) or WebSocket (30020) to read and write
  properties and call functions. A call can be made undoable in the
  editor.
- **Look (UE5's "Starship" style).** Flat dark greys, one blue accent,
  SVG icons, a clean sans-serif font, compact rows, and tabs for every
  panel.

## What Meridian should take, and what not

| Unreal | Meridian today | Take? | Meridian version |
|---|---|---|---|
| Viewport panel + viewport toolbar | scene behind the dockspace | **yes, first** | The renderer draws into an image the size of the Viewport panel, and ImGui shows it there. The toolbar holds Perspective, view mode, show flags, camera speed, Realtime, Game View and Stats. |
| View modes / buffer visualisation | 7 debug views in a combo | yes | The view-mode menu: Lit, Base colour, Lighting (sun / ambient / specular), LOD, Texel density, Luminance (EV); new ones later (normals, roughness, motion), which the capture code already produces. |
| Show flags | `Effects` toggles in a flat list | yes | Registered bool settings flagged `showFlag`, shown as one checklist: clouds, grass, trees, contact shadows, bloom, far field, forest patches, parallax, ... They stay settings, so they are also `set` commands. |
| `stat unit` / `stat gpu` / ProfileGPU | Stats panel | yes | `stat unit` and `stat gpu` as text drawn over the viewport (toggled from the toolbar or the console). The Stats panel stays; a one-frame pass capture comes later. |
| Outliner | none | **yes, without inventing a scene graph** | "World objects" for what the frame is made of: Sun, Sky atmosphere, Clouds and weather, Post process, Exposure, Shadows, Global illumination, Terrain, Forest and placement, Grass, Camera. Each registry setting names its object. Selecting an object shows its settings in Details; selecting a pixel shows that instance (mesh, material, the light split). |
| Details panel (grid, categories, reset arrow) | inspector rows | **yes** | Name \| value grid; categories within an object; a reset arrow (yellow when changed); the source layer on hover; phase badges as small icons; advanced settings folded. |
| Console with autocomplete + Output Log | console panel | yes | Autocomplete over commands and setting keys (Tab, as Unreal's `~` console does). A separate Output Log with categories (Renderer, Settings, Commands, Selection) and a filter. |
| CVar layers + "set by" column | built (registry, layers) | already | Shown in Details (hover) and in a "Project Settings" window: the full registry by domain, with the baseline file as its "Save". |
| Editor Preferences vs Project Settings | one stack | yes | Editor Preferences per user: UI scale, fly speed, key bindings, layout (`~/.config/meridian/editor.json`). Project Settings: `presets/baseline.json`. |
| Undo/redo (transactions) | none | yes | Ctrl+Z / Ctrl+Y over live edits: each committed edit is a snapshot of the Live layer. |
| Play / Simulate (PIE) | F1 toggles game | yes, simply | A Play button enters the game (game camera and controls), and Esc returns to the editor. In the editor, Esc never quits (Ctrl+Q does). |
| Camera bookmarks (Ctrl+1..9) | `--capture-views` lists | yes | Bookmarks saved as a views file: the same format capture runs read, so a bookmark is also a capture view and a report view. |
| Remote Control API | console commands | **yes**: the agents' half | A local HTTP/WebSocket server (localhost only, off by default) taking the same JSON commands: `set`, `get`, `list`, `select`, `capture`, `stats`. Agents drive the open editor the way Unreal tools do. |
| Starship look | ImGui defaults + colours | yes | An open font (Inter, SIL OFL) and an icon font (Lucide, ISC licence), vendored under `third_party/fonts/`. Starship-like greys, one accent, 4 px spacing, icon buttons with tooltips. |
| Content Browser | none | later | Assets (models, presets, grades, routes, views) with thumbnails; useful once objects can be placed. |
| Transform gizmos, placing actors, Modes (landscape, foliage painting) | none | later | Needs an editable scene (placed instances with saved transforms), which Meridian does not have yet. |
| Blueprints, Sequencer, material graph, Niagara | none | **no** | Large systems with no use here yet. |
| Separate editor and game targets | one binary, F1 | yes, at the end | Moving the world setup out of `main.cpp` into a game module that both `meridian-editor` and `game` link: the engine/game split the project asked for at the start. |

## Layout

```
┌ File Edit View World Window Help ───────────────── [project] ──┐
│ [Save] [▶ Play] [⏸] [⟳ Restart]   [Lit ▾] [Show ▾] [Stats ▾]   │  main toolbar
├──────────────┬──────────────────────────────────┬──────────────┤
│ Outliner     │ ┌ Viewport ─────────────────────┐ │ Details      │
│ ▸ Sun        │ │ Persp ▾ Lit ▾ Show ▾ ⚡x1.0 RT│ │ Sun          │
│ ▸ Sky        │ │                               │ │ ▾ Light      │
│ ▸ Clouds     │ │     (the frame, at the        │ │  Azimuth  ↺  │
│ ▸ Post proc. │ │      panel's size)            │ │  Elevation   │
│ ▸ Shadows    │ │                               │ │ ▾ Shadows    │
│ ▸ GI         │ │  stat unit: 8.1 ms GPU 7.4    │ │  Blend    ↺  │
│ ▸ Terrain    │ └───────────────────────────────┘ │ ▸ Advanced   │
│ ▸ Forest     ├──────────────────────────────────┤              │
│ ▸ Camera     │ Output Log │ Console │ GPU        │              │
├──────────────┴──────────────────────────────────┴──────────────┤
│ 3 live edits · restart pending · RMB fly · LMB select   Ctrl+` │  status bar
└─────────────────────────────────────────────────────────────────┘
```

## Order (each step usable on its own)

1. **Look and viewport.**
   - Fonts, icons and the theme.
   - The Viewport panel. The renderer gets an offscreen output image the
     panel's size, resized with the panel (it already rebuilds targets on
     a window resize); the game binary keeps drawing to the swapchain.
   - The viewport toolbar: view mode, show flags, speed, Realtime, Game
     View, stat overlay.
   - Esc no longer quits.

   This is the step that changes how it feels.
2. **Outliner and Details.**
   - World objects: a field on each registry entry.
   - The property grid with reset arrows, and undo/redo.
   - The Project Settings and Editor Preferences windows.
   - Migrating more settings (design step 2) fills these.
3. **Play/Stop, camera bookmarks, the Output Log, console autocomplete.**
4. **Remote Control** (localhost JSON over HTTP/WebSocket) for agents,
   with `--list-commands --json`.
5. **Separate targets**: `meridian-editor` and `game` over a shared game
   module.

Shader hot reload (the settings design's step 1b) fits between 1 and 2;
it matters most for trying techniques.

## Open questions

1. **Fonts and icons vendored in the repo:** Inter (OFL) and Lucide (ISC),
   about 1 MB. Or other choices?
2. **The viewport's frame size.** The panel is smaller than the screen, so
   GPU timings in the editor won't match full-screen runs. Show the
   viewport's resolution in the stat overlay, and keep performance gates
   on fullscreen game runs, as today?
3. **The Remote Control server.** Off by default, localhost only, enabled
   by `--remote PORT`?

## Sources

- [Unreal Editor Interface](https://dev.epicgames.com/documentation/unreal-engine/unreal-editor-interface)
- [Level Editor](https://dev.epicgames.com/documentation/unreal-engine/level-editor-in-unreal-engine)
- [Viewport Toolbar](https://dev.epicgames.com/documentation/en-us/unreal-engine/viewport-toolbar)
- [Viewport Show Flags](https://dev.epicgames.com/documentation/en-us/unreal-engine/viewport-show-flags-in-unreal-engine)
- [Viewport Controls](https://dev.epicgames.com/documentation/en-us/unreal-engine/viewport-controls-in-unreal-engine)
- [Level Editor Details Panel](https://dev.epicgames.com/documentation/en-us/unreal-engine/level-editor-details-panel-in-unreal-engine)
- [Stat Commands](https://dev.epicgames.com/documentation/en-us/unreal-engine/stat-commands-in-unreal-engine)
- [Introduction to Performance Profiling](https://dev.epicgames.com/documentation/unreal-engine/introduction-to-performance-profiling-and-configuration-in-unreal-engine)
- [Unreal Insights Reference](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-insights-reference-in-unreal-engine-5)
- [Remote Control API HTTP Reference](https://dev.epicgames.com/documentation/en-us/unreal-engine/remote-control-api-http-reference-for-unreal-engine)
- [Remote Control API WebSocket Reference](https://dev.epicgames.com/documentation/en-us/unreal-engine/remote-control-api-websocket-reference-for-unreal-engine)
- [Unreal Editor Preferences](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-editor-preferences)
