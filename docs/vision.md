# Vision

Agreed with the owner on 2026-12-21. The owner corrects this page; agents work
from it. Where another document disagrees with it, this page wins.

## The one sentence

> "I want to feel like the monitor is almost like a window, the quality of our game and engine has to be so absurdly
> convincing that the player thinks it's real life. For that we need to convince the player's eyes and brain."
> (the owner, 24 December 2026)

Work that doesn't bring the picture closer to this waits. The world is seen **on foot**; there is no flying in the game for now.
**One small spot of 100 to 200 m is finished first**, then it spreads to the valley.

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
  reference.

## How we judge "good"

1. **Against real footage**, side by side, at eye level: looking ahead, looking
   down at your feet, and under trees.
2. **Moving**, at walking speed, not only standing still.
3. **By the owner's eye.** Numbers catch regressions; they don't decide what
   looks real.
4. **90 to 120 fps on an RTX 4080 at 2560x1440**, as it is played. Every change states
   its cost, and a cost has to buy something visible.

## Where we are (24 December 2026)

- **The place is a valley**, the Maroon Bells in Colorado: 8 by 8 km of real heights, rock, scree, stones and meadow made from
  their causes. The first test world is gone.
- **The picture is path traced**, and nothing else. The first renderer is gone too.
- **One can walk in it,** push stones, and see plants give way.
- **It does not hold up next to photographs yet.** The owner on 24 December: "the photorealistic, correctness and so on still
  need lots of work until im satisfied."

## The goal

**The valley holds up next to real photographs and footage while you walk and fly through it**, at any hour, at the speed it is
played. Then trees, water and weather in it, at the same quality; then other places.

- **Small and finished before large.**
- **One ranked list of what still looks unreal** (`open.md`), from the same views and flights every time, next to photographs.
  Worked from the top, one thing at a time, until the owner accepts it.

## Who does what

- **The owner** directs: picks the references, judges each result, decides.
- **Agents** propose, build, measure, and show results side by side, including
  the ones that failed.
