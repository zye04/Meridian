# The forest's rule (2026-12-24)

Status: **agreed on 24 December 2026, being built.** The owner: "go ahead with the plan, leave avalanches out for now", and "engine and game are separate matters". Stage 2 of `forest.md` in detail. The owner: "the goal is not an absolute replica of the place", and it has to be "a engine capability and
not a hard coded tweak for the game". What is judgement and not measured says so.

## What decides where trees stand
Studied on the survey's tiles 3130 and 3230 (2 km2), each time taught on one and tried on the other (`meridian-research/trials/forest-rule/`). **Tile 3128 has not been opened for it.**

- **What comes down from above** (*left out for now, the owner's word; the finding stays for later*). Snow let go on slopes of 30 to 55 degrees, not on ridges, and run downhill until its line of 22 degrees meets the ground. From the land's shape alone it finds
  the real bare gullies and treeless swaths: where it runs over 0.3 m deep, spruce covers 1 to 3 % of the ground instead of 15.
- **Warmth and sun decide aspen**: with altitude and the summer's sun alone the prediction follows the real woods at 0.85 (over 120 m, on the tile it wasn't taught on).
- **Spruce takes what is left**: ribs, steep and shaded ground. No single cause explains it (0.25 to 0.35), so it can't be a rule of its own. It has to compete.
- **Cold is a limit, not a liking.** Learned from two tiles that end at 3,750 m, the rule grew spruce up to the summits; as a limit from the place's treeline it fits the other 59 km2: 9 % of the
  land under spruce, 8 % by satellite. It still has too much between 3,450 and 3,750 m (14 and 6 % against 5 and 0).
- **A stand closes or it stays open.** Trees shelter one another, thick grass keeps seedlings out. Without that the numbers were right and the picture wrong: single trees sprinkled everywhere.
- **The rest is chance and history** (fires, seeds, who came first): patches of 16 to 128 m, as strong at each size as measured.

## How others do it
| | They | We take |
|---|---|---|
| Horizon Zero Dawn (GDC 2017) | maps of density, turned into things by a dither; same result for all, whoever asks | one map that all read; cells that need no order. A dither alone doesn't space trees by size |
| Far Cry 5 (2018) | conditions for each species, then "several species will fight for the ground" | the same, without painting |
| Makowski 2019, Pałubicki 2022 | species with a bell over temperature and rain; up to 500,000 plants grow, shade and thin each other out over centuries | the bells, and that the larger wins. Not the growing over time: it needs all of a place at once, ours has to work cell by cell |
| Flow-Py 2022, NAKSIN 2020 (Austria, Norway) | avalanches from heights alone: where they start, a line that stops them | both, in one sweep down the land |

## The capability
    heights, latitude, treeline ─► causes: cold, sun with the shade of mountains, slope, water, ribs
    species (text): a bell over each ─► StandMap, cooked, 4 m: who holds the ground, how closed, how old
    StandMap ─► trees, cell by cell, larger first ─► TreeRecords, as today ─► picture, physics, wind
             └► the forest from afar, and later the ground under it
1. **`forest/causes.h`** (`meridian_forest`): what the land's shape says to a tree, each cause with a name. Species files name causes, and a new one (what comes down from above, say) is one more
   entry there and no change to the rule.
2. **`forest/stand_map.h`** (`meridian_forest`): species compete for every 4 m, open ground is one of them. Cooked once, read by all.
3. **`forest/growth.h`**: trees out of the map, the larger first: one stands if no taller one that stands is within reach of both crowns. That hangs on its neighbours alone, so any piece can be
   grown by itself. Neighbours are of like age; young ones huddle.
4. **Species files** say how a tree lives: its bells, how tall at which cold, how wide, how close. **The place** lists its species and its climate.
5. **The survey leaves the place** when the marks are met, and stays for `meridian-cook --check-forest`.

No engine code names a tree, a mountain or snow.

## The far forest
The rule grows 826,000 trees on the 64 km2, 499,000 of them spruces (aspens have no model yet and are not drawn); before there were 40,724. The plan was to draw far ones in groups, for fear of the traced scene's list. Measured, the list is cheap
(127,000 things: 0.3 ms). What costs is each far tree's own weight: 17,787 triangles for one that is three pixels tall, which bounced light has to cross (2.9 to 4.8 ms where one looks out over the
valley). So lighter versions for far away come first, and groups only if those don't do.

`tools/trees/far-levels.py` makes them for any tree: needles or leaves are gathered into clumps, one triangle each, that cover as much, face the light as they did and have a material of their own for
the small shadows they lost. Against the finest spruce, from twelve sides and with the sun at three places:

| | Triangles | Covers | Light, by the sun's place and of the sky |
|---|---|---|---|
| used at first, third and fourth | 137,732 and 17,787 | **1.15 and 1.51** | too dark where the sun is behind |
| first try, third to seventh | 80,000 to 40 | 1.00 to 1.02 | **1.13 to 2.6: pale**, for the tool saw no shadow shorter than 6 cm, and needles shade one another over one or two |
| now, third to seventh | 80,000, 12,000, 1,800, 260, 40 | 1.00 to 1.01 | 0.93 to 1.12; of the sky 0.99 to 1.00 |

Held against a valley with every tree at full detail, in the game's own picture: they change it by 0.99 of what full trees do in one view, 0.89 to 0.99 in the other.

**Right before the eye** a tree is drawn from its parts (`TreeShape::parts`): a few branches with all their needles, set thousands of times (2,323 for the spruce), and bark with relief. From 5.5 m on (times its size) what
stands for several needles is as thin as a pixel, and the whole tree takes over, for each kind of ray at its own distance. 24 trees at most; where there are more the distance shrinks for all alike.

So distant spruces were half as fat again as they should be. A tree of under 16 pixels turns to its next level in one frame: a quarter fewer things.

## Marks it has to pass, and where they stand
Taught on both squares, four forests of the same rule each (other chances), 24 December, `tools/tree-survey/compare.py`. The rule has **no avalanches** in it.
| | Mark | Square 3130 | 3230 |
|---|---|---|---|
| Trees in all, each species | within 1.25 times | spruce 1.0, aspen 1.2 | 1.2, 1.0 |
| By 75 m of altitude, typical | spruce 1.4 times, aspen 1.9: so much two real squares differ | met | met |
| Heights: middle, tallest twentieth | 1.35 and 1.15 times | spruce met; aspen's middle **1.48** | spruce met; aspen's middle **1.38** |
| Treeless land (crowns under 1 % of 20 m around) | within 5 points | 19 (real 23) | 7 (8) |
| Closed woods (crowns over 60 %) | within 1.34 times | **4 (real 8)** | **14 (22)** |
| Patches at each of four sizes | within 1.34 times | met | met |
| 3128, never opened | all of the above | waits until the bold ones are met | |
| Other mountains | a second land, only the place's numbers changed: treeless over its treeline, beside its aerial photo | Many Glacier, Montana (latitude 48.8, treeline 2,100 m): 1,062,453 trees, dense below and none over the treeline; by eye, not yet beside its photo | |
| Same for all | a cell the same to the byte, in any order, from any thread | met (test) | |
| Time | maps under 5 s once, all trees after that | 3 s, then 0.5 s for 826,000 trees | |
| Speed | all trees at most 1.3 ms on the forest route at 110 degrees; slowest 1 % no worse than before | open route 0.75 ms (92 fps, slowest 1 % 71; without trees 99 and 80). **Inside dense forest 2.7 ms: 80 fps, slowest 1 % 68**: 1.0 the near needles, 0.95 the list of things, 0.8 light | |
| In motion | nothing found that pops, walking, turning, flying and in the second after a stop | walking and turning: no tree pops. Flying and stopping not looked at yet | |
| The owner's eye | real beside ours: spot A, the distance, the air | waits | |

Taught on one square and tried on the other, numbers, patches and tallest trees hold within the marks or just beside them; what one square can't teach is land lower or higher than its own.

**Two marks are changed.** `forest.md` asks for 25 % in every 75 m of altitude. The two real squares, side by side in one valley, differ by 1.4 times (spruce) and 1.9 times (aspen) themselves: that mark
could only be met by copying. Middle heights likewise: the same squares differ by 1.3 times, so 1.35 instead of 1.15.

**3128 is opened once**, when all else is met. Should the rule fail there, that is written down, and the next final test needs a square nobody has seen.

## Steps
| | Built | Seen |
|---|---|---|
| 0 | the film still owed: today's forest and meadow in motion | what pops now, before anything changes |
| 1 | `causes.h` with the sun behind the shade of mountains, tests | - |
| 2 | `stand_map.h`, `growth.h`, species files, tests; aspens and closed woods until the bold numbers are met | a map: real beside ours |
| 3 | far trees as light as they look small | the whole valley wooded, from spot A and from the air, at speed |
| 4 | 3128, a second mountain; the survey leaves the place | the result, whatever it is |

Then the aspen, studied from leaf to grove as the spruce was. Until it is accepted, places for aspens are kept free in the picture and nothing stands in for them.

## Not known
- Why real aspen groves are so closed and so sharp at the edge: probably each is one plant with one root. Their size from the literature is up to 43 ha, but most are small. Step 2 measures ours.
- Whether spruce keeps to rough ground. It looks so in the photo, and roughness of 1 to 4 m helps a little (0.25 to 0.31), but laser heights are rougher under trees anyway. Left out until that is told apart.
- Avalanche tracks will carry trees until what comes down from above is a cause: in the real valley they are bare. Everything measured above was with it; without it is measured in step 2.
- Wind and drifting snow at the treeline (islands and ribbons of trees) are not in it.

## Sources
van Muijden, GDC 2017 (from summaries of its slides); Ubisoft on Far Cry 5, PlayStation Blog, 22 March 2018. Makowski and others 2019, doi 10.1145/3306346.3323039; Pałubicki and others 2022, doi 10.1145/3528223.3530146.
D'Amboise and others 2022, Geosci. Model Dev. 15, 2423 (Flow-Py). NGI 20150457-10-TN, 2020 (NAKSIN). Bebi and others 2009, For. Ecol. Manage. 257, 1883 (its abstract: forest holds snow from 30 % crowns, without gaps over 25 m).
Aspen groves: DeWoody and others 2008. Survey, photos and satellite as in `forest.md`.
