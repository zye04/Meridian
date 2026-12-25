# The forest: fast, varied, alive (2026-12-25)

Status: **being built.** The owner, of three things named as not good yet (speed in dense forest, every spruce the same tree, no wind): "Adress the point that you said arent good yet, it needs to be
properly implemented and researched." Continues `forest-rule.md`. What is judgement and not measured says so.

## 1. Fast: nothing is carried that nobody can see

**Found** (dense forest route, 25 December): trees cost 2.7 ms there instead of 1.3. The traced scene's list holds 366,000 trees. Of those in view and over a pixel tall, the land hides **68 to 93 %** (six
places: behind ridges, over the edge of a slope); in that forest 214,000 are in view and 27,000 can be seen.

| | They | We |
|---|---|---|
| NVIDIA's forest (December 2026) | list rebuilt in parts, groups of far plants in one piece, the farthest painted into the ground | their list is one vendor's; groups cost memory for each group |
| NVIDIA's guide to ray tracing | "including the entire scene is not optimal": cull by view; merge what overlaps | by view only, so far |
| Games on heights | what a ridge hides is left out (horizon culling, since the nineties) | **this**: any vendor, no memory, and it saves the rays' way too |

- **The horizon** (`land_horizon.comp`): every frame, from the eye, how high the land stands in every direction, by distance: 2,048 directions, 256 distances that grow. A tree is there if its top stands
  over the land before it, or its shadow's way does. The land is taken lower than it is and trees taller, so nothing seen is ever missing. Trees within reach of bounced light stay, hidden or not.
- **Bounced light meets light trees**: from the 12,000-triangle level on, whose cover and light are the full tree's.
- **Right before the eye, by the bough**: only what is near of a tree is drawn with all needles, not all 18 m of it.

| Marks | | Where it stands (25 December) |
|---|---|---|
| Picture | the same surface in every pixel with and without the horizon, in ten views (noon, low sun, morning, night) | met: nothing missing; 21 to 1,489 of 1.6 million pixels differ by some centimetres within a tree, where needles that touch are met in another order |
| In motion | nothing appears behind a ridge as one walks or flies over it | walked, not flown yet |
| Speed | trees at most 1.3 ms inside dense forest too; 90 fps there; slowest 1 % within 10 % of what it is without trees | 1.33 ms (was 2.7); 90 fps (was 80); 77 (was 68; without trees 85) |

What each part brought, standing in dense forest: horizon 385,000 things to 83,000, 0.6 ms; bounced light on lighter trees 0.95 ms; asking patches of 64 trees before trees 0.4 ms. **Bounced light must not meet the
far levels**: they cover as much from outside, but from within light leaks through them, and the darkest places were 1.5 to 2 times too light.

## 2. Varied: no two alike

**What real ones differ by** (photographs `photos/spruce`; our survey; literature):
- *Age*: little ones are broad and green to the ground, old ones slim spires. In the survey a tree of 4 m is 0.67 times as wide as tall, one of 20 m 0.28 times.
- *Company*: alone, 5.5 m wide at 14 to 18 m of height and green to the foot; in company 4.6 m, and what is in shade below is dead: bare grey twigs, then a bare trunk.
- *Luck*: several tops, a broken one, a side without boughs, a lean.
- *Dead and standing*: some 52 of 1,150 stems a hectare (forest inventory), silver and bare, for decades.
- *Treeline*: bent, one-sided, matted at the foot where snow protects it.

**The capability**: a species has *shapes*, and each says for which trees it stands: how tall, how closed the wood is around it, how near the treeline, alive or dead. The forest's rule already knows all four
at every tree. Shapes of one species share their branches, so ten cost little more than one. The grower (`tools/trees/`) takes a tree's life as numbers (years, light from the sides, lean, what broke) and
knows no scene.

**How a tree is kept** (today's one spruce takes 840 MiB; ten such are impossible):
| Seen from | Drawn as |
|---|---|
| right before it (5.5 m) | the species' real branches, with every needle: some 20 meshes that all its shapes share, set some thousand times |
| up to some 25 m | *pieces*: each bough as one, its branches as small pictures of themselves, needles, relief and all, on a dozen cards each |
| further | all pieces in one mesh; then clumps (`far-levels.py`) |
A piece knows where it leaves the trunk and how loose it is: what the wind turns. One file holds a species: `X.tree`, beside a glTF with the meshes (`geometry/tree_model.h`).

| Marks | |
|---|---|
| Shapes | at least ten spruces: three ages alone, three in company, one at the treeline, two dead, one broken; none stretched by more than 1.35 times |
| Beside photographs | each kind beside one of its kind |
| Dead ones | 4 to 5 of 100 (by the inventory), more in old closed woods |
| Neighbours | of the 8 trees nearest to any, at most 2 of one shape |
| Memory | all of it under 2 GB |
| Speed | no slower than before by 0.2 ms |

## 3. Alive: wind

**How real trees move**: a conifer is a beam held at its foot. Its own sway goes with its thickness over the square of its height (Moore and Maguire 2004, 602 conifers; Jackson and others 2019: "a cantilever
beam approximation adequately predicts the fundamental frequency of conifers"): a tree of 5 m sways about once a second, one of 20 m once in two or three. Drag bends it downwind, and gusts make it swing around
that. Its boughs have their own, faster sway, which takes the trunk's away (damping by branching), so it never swings like a pendulum. Leaning needles stream before a bough bends.

| | They | We |
|---|---|---|
| Crysis (GPU Gems 3, 16), SpeedTree | trunk, bough, leaf: each level its own sway, corners moved one by one | corners can't be moved: that would build each tree's ray structure anew every frame |
| NVIDIA's forest | stiff parts, each turned as a whole; far trees as fewer parts, then as one | **this**, driven by our own wind field |
| Our grass | leans as a whole; motion is the same function of last frame's wind | the same function for trees: exact motion for the denoiser |

- A tree leans by its height squared, in steps of its trunk. Far away it is one piece, sheared.
- Near, every bough turns about where it leaves the trunk, and carries its twigs, which stir on their own.
- One function of the wind there, the tree's own number and time; nothing is remembered, and any frame can ask for the one before.

| Marks | |
|---|---|
| Sway | own frequency within 20 % of the measured relation, 3 to 25 m tall |
| Joints | no bough leaves its trunk by more than a millimetre |
| Motion | what the denoiser is told against what moved: within a tenth of a pixel |
| Calm | with no wind the scene is the same as without the feature, to the bit |
| Look | beside a film of real spruces in such wind |
| Speed | at most 0.3 ms |

## Order
Speed, then shapes, then wind: each committed when its marks are measured, with what isn't met written here.

## Sources
Jackson and others 2019, *An architectural understanding of natural sway frequencies in trees*, J. R. Soc. Interface (accepted text read). Moore and Maguire 2004, doi 10.1007/s00468-003-0295-6 (abstract). NVIDIA, *Best practices for using RTX
ray tracing* and `vk_forest_ray_tracing`, implementation notes. GPU Gems 3, chapters 6 and 16. Binkley and others 2003; Rocky Mountain forest inventory (dead stems), as in `forest.md`.
