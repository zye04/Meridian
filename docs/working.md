# How we work

The owner directs: picks the references, judges every result with their own eyes, decides. Agents propose, build, measure and
show, the failures too.

## Rules

- **Photographs are the measure**, not other engines and not our own earlier pictures.
- **A visible fault is fixed, not asked about.** Every fault seen in a picture is told to the owner.
- **One thing at a time,** finished before the next begins.
- **What the owner approved is the default in the code**, never only a flag in a start script.
- **When a fault is reported, look first whether it was mended before**: `decisions.md`, git, the tag in `README.md`.
- **Calm over crisp.** No more sharpness if it costs rest in motion.
- **The engine knows no asset, place or species.** Those are files in `content/` and `assets/`.
- **Not only for one machine.** Budgets come from what the machine has; what only one vendor's cards can do has a fallback.
- **Nothing is protected.** Old techniques, assets and decisions go when something measurably better is there.
- **Libraries by trial on our own work**, the lesser known and our own code included, not by fame.
- Install nothing on the system without asking.

## When something is done

1. It is right in the picture: standing still, in flight, turning and **in the second after a stop**; at noon and at a low
   sun; from eye height and from the air; at 90 degrees (what the owner plays since 25 December 2026; 110 before), 2560x1440, DLSS Quality.
2. It holds up next to a photograph of such a place.
3. All unit tests pass, and `tools/scene-check.sh` shows that nothing else moved, or what did and why.
4. Its cost is measured moving, before and after.
5. Its page is right, and why it is so stands in `decisions.md`.
6. The owner has seen it.

## Checks

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release && cmake --build build-release -j 12
./build-release/tests/tests                            # all unit tests, about half a minute
tools/scene-check.sh save DIR                          # five views: the traced scene and its surfaces, to the bit
tools/scene-check.sh compare DIR DIR2                  # is it the same scene?
cmake -S . -B build && cmake --build build -j 12       # the strict build: memory checks, Vulkan validation; slow
python3 -I tools/land-levels.py DIR VIEW...            # do the land's levels of detail agree?
python3 -I tools/frame-pacing.py BENCH.csv FILE.route  # how fast and how even
```

- **The graphics card is shared with the player.** Every run goes through `flock /tmp/meridian-gpu.lock` (`play.sh` and
  `scene-check.sh` take it themselves). Shaders are reloaded while the game runs: don't edit them then.
- **Wanted speed:** 90 to 120 fps as it is played, on an RTX 4080. Two runs of one build differ by about 0.3 ms.
- Path traced pictures never repeat exactly; the scene check compares what the rays can meet instead.

## Commits

One thing per commit; the message says what changed and why. No attribution lines for AI. Push and merge only when the owner
says so.
