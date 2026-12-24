# Vision

Agreed with the owner on 2026-12-21. The owner corrects this page; agents work
from it. Where another document disagrees with it, this page wins.

## What Meridian is

An engine for natural places that look real **while you move through them**, not
only in a still. Building a great engine and learning from it come first;
shipping a game comes later.

- **In scope:** image fidelity, light, materials, ground, vegetation, sky,
  motion (wind, stability, no ghosting), performance, and the editor used to
  work on them.
- **Also in scope** (owner, 2026-12-24): physics, trees, water and weather, as
  parts of one shared world. The engine's structure comes first; they follow in
  the order of the engine plan.
- **Out of scope for now:** gameplay, characters, audio.
- **Any landscape on Earth, eventually**, at the same quality and correctness.
  The first place is a test of the engine, so systems must not assume a forest,
  a climate or a data source.
- **Nothing is protected.** Existing techniques, the owner's own suggestions and
  earlier decisions all go when something measurably better exists.
- **Not a target:** matching another engine. Real photos and video are the
  reference. (Older documents aim for parity with the Chlorophyll Engine.)

## How we judge "good"

1. **Against real footage**, side by side, at eye level: looking ahead, looking
   down at your feet, and under trees.
2. **Moving**, at walking speed, not only standing still.
3. **By the owner's eye.** Numbers catch regressions; they don't decide what
   looks real.
4. **Fast on an RTX 4080 at 2560x1440.** No fixed frame rate: every change
   states its cost, and a cost has to buy something visible.

## Where we are (measured 2026-12-21, play.sh view)

| Finding | Evidence |
|---|---|
| The ground is the biggest gap, and it is content | In the base-colour view the meadow is one flat green. Ground cover is switched off. The path tracer, given the same ground, looks just as flat. |
| The terrain data can't give near detail | 0.5 m between height samples over 4 km. What you see at your feet needs centimetres. |
| Light is the second gap, mostly under trees | Path traced, the forest interior has depth and dark shade; the raster version is hazy and washed out. |
| Path tracing is within reach | The reference tracer, not optimised for real time, takes 17 ms (meadow) and 22 ms (forest) for one sample per pixel at 2560x1440. The raster frame takes 11 to 17 ms. |
| The trees are a good base | The trunks, branches and crowns hold up. Close leaves are still too plain. |

Not in those path-tracing times: grass and other ground cover, wind, and the
denoiser.

## Direction

- **Path tracing becomes the main renderer, if a prototype proves it**: noise
  removed by DLSS Ray Reconstruction, which the engine already supports. The
  raster path stays until then. No more work on raster lighting approximations.
- **Small and finished before large.** One place at final quality, then grow it.
- **The Napf goes.** It stays only as a test scene until the new place exists.

## The goal

**One forest clearing, about 50 x 50 m, that holds up next to real footage while
you walk through it.** Real ground (soil, litter, twigs, stones, grass, moss as
geometry), trees that move in the wind, and path-traced light.

1. **Path-tracing prototype** on today's scene: a live, denoised, moving view
   beside the raster one. Decides the renderer.
2. **Ground**: one patch of a few metres at final quality, looking straight down.
3. **The clearing** built from that ground, with the trees and wind.
4. **Grow** it outwards, keeping the quality.

A clearing because the tree models are already good, not because forests matter
more. The editor grows with this: live shader reload and debug views first,
because steps 1 and 2 use them every day. Its new look is postponed.

## Who does what

- **The owner** directs: picks the references, judges each result, decides.
- **Agents** propose, build, measure, and show results side by side, including
  the ones that failed.
