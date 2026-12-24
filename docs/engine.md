# How the engine is built

C++23 and Vulkan 1.3. The whole picture is path traced; there is no other renderer. Ray tracing hardware is required. DLSS Ray
Reconstruction removes the noise; without it (`--rr off`, other vendors' cards) the picture stays noisy, which is an open gap.

## Folders

A topic has the same name in `engine/include/meridian/`, `engine/src/` and `engine/shaders/`.

| Folder | What lives there |
|---|---|
| `core/` | window, camera and routes, log, files, what is cooked once and kept, frame statistics |
| `terrain/` | the land: heights, places and kinds as text, ground cover, rock, stones, its tiles, solid ground, what stands where |
| `physics/`, `world/` | solid ground, walking, stones that move; the store of entities, permanent keys |
| `geometry/` | glTF models, KTX2 textures, vertex packing, shapes from afar |
| `sky/` | atmosphere, sun, moon, stars, clouds, weather, wind |
| `renderer/` | the frame, and what the graphics card holds |
| `post/` | exposure, grade, glare, the TAA fallback; DLSS is `engine/dlss/` |
| `control/`, `app/`, `editor/` | settings and commands; the program around a game; the editor |
| shaders only: `land/`, `reference/`, `lighting/`, `common/` | the land's tiles and plants; the path tracers; the BRDF and haze; what all share |

`game/` is the game: which place, its look, its weather. `content/` is the world as text. `tools/cook` prepares assets.

**Libraries**, each may use only those before it: `meridian_core`, `meridian_land` (no Vulkan), `meridian_physics` (Jolt, known
to `physics.cpp` alone), `meridian_world`, `meridian` (renderer and app), `meridian_editor`.

## One frame

`Renderer::draw` in `renderer_frame.cpp`, in this order; the names in brackets are the passes F3 shows.

1. The land's tiles near the eye are made, dropped and refined (`land`); all that can be hit goes into the traced scene: hand-placed
   things, tiles, loose stones, plants and stones (`upload + tlas`).
2. The sun's shadow over the heights, for light far away (`terrain shadow`).
3. The sky's tables, the light in the clouds, their shadows (`atmosphere`, `cloud light`, `cloud shade`, `weather`).
4. What earlier paths found is taken into the light memory (`light memory`).
5. What the camera sees, and the sun on it (`path tracing`); then the bounced light, beside the clouds' march
   (`clouds + bounces`).
6. Clouds are resolved over time and laid over the picture, with their shadows in the haze (`cloud resolve`, `cloud composite`).
7. DLSS Ray Reconstruction: noise out, 1440p out of fewer pixels (`aa`).
8. Glare, exposure, the camera's curve and the grade (`bloom`, `exposure`, `tonemap`).

## Conventions

- **Units:** metres, y = 0 is sea level; the atmosphere counts in kilometres. Light in lux and cd/m², multiplied by last frame's
  exposure before it is stored, so 16 bits are enough.
- **Space:** right-handed, y up, the camera looks along -z. Depth is reversed: 1 is near, 0 infinitely far. `Mat4` is
  `m[column][row]`.
- **Relative to the camera:** matrices hold no translation; shaders subtract `cameraPosition` first. Positions kilometres away
  would lose precision otherwise.
- **Motion** is `previous - current`, in shares of the picture (DLSS's way).
- **The planet is round only to the eye:** the world, physics and rays between surfaces are flat; what the camera sees drops by
  d² / 2R (`curvatureDrop`).
- **Wind and clouds** move by offsets added up over time, never by speed x time, or a change of speed would make them jump.
- **"Must match"** in `gpu_types.h` means it: the struct is declared again in the shader named there. Change both; the
  `static_assert`s hold the shader's offsets.
- **The land is made twice**, by the graphics card (`land_make.glsl`) and the processor (`ground_cover.cpp`, `rock.cpp`), and
  both must agree number for number: physics stands on the one, the eye sees the other. `--set land.check=on` compares them.
- **Shader files** have unique names; one includes another by its bare name.
