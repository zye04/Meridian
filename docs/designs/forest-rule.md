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
3. **`forest/growth.h`**: trees out of the map. Three sizes, each asked only against the larger ones within 8 m, so a cell needs its neighbours' edges and nothing else. Neighbours are of like age.
4. **Species files** say how a tree lives: its bells, how tall at which cold, how wide, how close. **The place** lists its species and its climate.
5. **The survey leaves the place** when the marks are met, and stays for `meridian-cook --check-forest`.

No engine code names a tree, a mountain or snow.

## What changes in the plan: the far forest comes along
The rule grows some 680,000 trees on the 64 km2; today there are 40,724. 83,000 of them stand within 1 km of spot A. The traced scene's list takes about 0.3 ms for 100,000 things (reckoned from our
22 ms for 7.9 million), so all of them would cost the whole budget before a ray is traced. So groups of far trees in one piece, planned for stage 4, are built together with the rule. It is also what the
distance and the view from the air need.

## Marks it has to pass
| | Mark | The trial, on the tile it had not seen (west, east) |
|---|---|---|
| Trees in all, on 3128 | within 25 % of the real number, each species | spruce -9, -5 %; aspen **-34**, +11 % |
| By 75 m of altitude | no further off than two real squares are from each other: spruce 1.4 times, aspen 1.9 | spruce **1.8**, 1.1; aspen 1.7, 1.3 |
| Heights, middle and tallest twentieth | within 15 % | spruce **20** and 8, 9 and 10 %; aspen **93** and **17**, **52** and **20 %** |
| Treeless land (crowns under 1 % of 20 m around) | within 5 points | 22 (real 23), 6 (8) |
| Closed woods (crowns over 60 %) | within a third | **2 (real 8), 9 (22)** |
| Patches at 16 to 128 m | within a third at each size | all but **one**: spruce at 128 m, 0.025 against 0.040 |
| Other mountains | a second land, only the place's numbers changed: treeless over its treeline, beside its aerial photo | not tried |
| Same for all | a cell the same to the byte, in any order, from any thread | - |
| Time | maps under 5 s once, a cell under 5 ms on a worker | - |
| Speed | all trees at most 1.3 ms on the forest route at 110 degrees; slowest 1 % no worse than today | - |
| In motion | nothing found that pops, walking, turning, flying and in the second after a stop | - |
| The owner's eye | real beside ours: spot A, the distance, the air | - |

**One mark is changed.** `forest.md` asks for 25 % in every 75 m of altitude. The two real squares, side by side in one valley, differ by 1.4 times (spruce) and 1.9 times (aspen) themselves: that mark
could only be met by copying.

**3128 is opened once**, when all else is met. Should the rule fail there, that is written down, and the next final test needs a square nobody has seen.

## Steps
| | Built | Seen |
|---|---|---|
| 0 | the film still owed: today's forest and meadow in motion | what pops now, before anything changes |
| 1 | `causes.h` with the sun behind the shade of mountains, tests | - |
| 2 | `stand_map.h`, `growth.h`, species files, tests; aspens and closed woods until the bold numbers are met | a map: real beside ours |
| 3 | groups of far trees in one piece | the whole valley wooded, from spot A and from the air, at speed |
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
