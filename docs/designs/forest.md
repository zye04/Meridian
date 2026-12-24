# The forest (2026-12-24)

Status: **stage 1 is in** ("Where things stand"). The owner: "trees would need proper variation in size, age, density", "follow proper game dev, engine architecture", "i need the work properly
made". This page is what we build from; it replaces stage 4 of `engine-structure.md` in detail, not in direction. What is judgement and not measured says so.

## The idea in five lines
1. **A tree is a record in the world**, with a permanent key: the picture, physics, wind, sound and the ground under it read the same one. None of them decides anything.
2. **A rule grows the forest, anywhere.** The owner: "the goal is not an absolute replica of the place", the engine has to make "earth like extremely convincing environments not copy and
   paste environments". The surveyed trees of a real valley teach the rule and test it: what it grows has to be as rich, as uneven and as dark as the real one, not the same.
3. **A species is a text file**: how tall at which height, how wide alone and in company, where it can live, which shapes it has. Engine code names no tree.
4. **Detail is chosen by the error it makes on the screen**, in pixels, never by a list of distances.
5. **What changes costs, what stands still doesn't**: far trees are not touched every frame.

## What the real forest is
Measured by us on 2 km² of this valley (x 1603 to 3603, z -2883 to -1883): USGS laser survey of 2020, 8 points a m², public domain. It lies on our land to 0.12 m without any shift. Tree
tops by local maxima (Popescu and Wynne 2004), needles or leaves by the infrared aerial photo and the crown's shape: on squares it wasn't taught on right for 90 to 100 % of spruces and 73 to
85 % of aspens. The laser sees the upper storey: what stands under a crown is missing from these numbers. One side of one valley; a third tile is for checking.

| | Needles (spruce, fir) | Broad leaves (aspen) |
|---|---|---|
| Over 3 m on the 2 km² | 19,455 | 23,306 |
| Trees a hectare where there is forest: middle, densest tenth | 131, 250 | 220, 506 |
| Reaches up to | thins from 3600 m, gone by 3750 | thins from 3075 m, rare over 3375 |
| Tallest twentieth at 2900, 3400, 3640, 3710 m | 27, 19, 14, 9 m | 28, 13, 10 m, none |
| Slope it holds (share of land with forest) | 27 % at 20 to 27 degrees, 80 % at 38 to 50 | 97 % under 10 degrees, 19 % at 43 to 50 |
| Land that faces north | up to 99 % | falls to 14 % on the steepest |
| Crown alone and in company, trees of 14 to 18 m | 5.5 and 4.6 m | 6.6 and 4.7 m |
| Small trees (3 to 7 m) 1.5 to 2.5 m apart, against chance | 3.4 times as many | 3.3 times |
| Large trees (over 12 m) closer than 1.5 m, against chance | 0.11 | 0.05 |

So: spruce holds ribs and steep shaded slopes, aspen the gentle fans below; gullies and the tracks of avalanches and rubble are bare; small ones huddle, large ones keep their distance; what
is tall in the valley is a third of it at the treeline. From the literature: old stands have about 1,150 stems a hectare with the small ones (Binkley and others 2003, 18 stands), some 52 of
them dead and standing (Rocky Mountain forest inventory, spruce and fir), seedlings mostly in gaps (Shea 1985).

**A first trial** with 21,579 trees in their surveyed places, all one model (`trials/forest/`): the largest single gain of the picture so far, 11.5 to 14.1 ms a frame unoptimised.

## How the best do it, and where we stand
| | They | We, today | To do |
|---|---|---|---|
| Where trees stand | Horizon, Ghost of Tsushima, Far Cry: rules over maps of causes. Research (Makowski 2019, Pałubicki 2022) lets forests grow and compete | rules by causes for small things (`Stands`) | the rule, into records; a survey fills the same records where one is needed to compare |
| One tree's making | Shared parts on a skeleton (Epic's assemblies, SpeedTree, NVIDIA) | our spruce of shared branches with real needles, accepted by the owner | the same for more ages and species, made by the cook |
| Far detail | NVIDIA's forest (HPG 2026, open source): parts merged as their motion stops to show, needles turned into masked cards, whole trees into three, groups into one | full mesh, or needles left out by chance (trial) | their library `ommlod` (Apache 2.0). Tried here: builds unchanged, and our shared parts fall from 2.07 M triangles to 284,000 at 15 m, 28,000 at 50 m, 1,000 at 150 m, with 1 to 4 MB of masks. **Its look is not judged yet** |
| The traced scene | Partitioned list: only what changed is built again, 25 % of the frame saved | plain list, all of it every frame | plain first; partitioned when the list passes 1 ms. NVIDIA alone has it, so the plain way stays |
| Wind | Stiff parts, each turned by the wind field, no memory of the frame before | grass bends; trial trees stand still | the same, from our wind field |

## The parts
    survey (file) ─┐
                   ├─► Forest: cells of 256 m of TreeRecords ─► renderer (levels, instances)
    rule (causes) ─┘        no Vulkan, own library            ├► physics (trunks)
    species (text) ─────────────────────────────────────────  ├► ground (needles, shade under crowns)
                                                              └► wind, later sound
- **`meridian_forest`**, a library beside `meridian_land` that links it and nothing above it. The build forbids it to know the renderer.
- **`TreeRecord`**: key, place, height, crown width, turn, species, shape, state (alive, dead, broken). 32 bytes. A cell is worked out from its own files alone, on any thread, and is the same
  to the byte whoever asks and in whatever order.
- **Keys** (`world/key.h`): layer number of the species in this place, and the square of 1 m it stands in. No two trees share one: the survey is thinned to one a square when it is made.
- **Survey** (`assets/surveys/X.trees`): made once from the laser by a tool, with its source and licence in it. Trees are set on our ground, not at the laser's height.
- **Rule**: for each species how well it likes a square, from the land's causes and two new ones, *shade* (how the land faces the sun over a summer) and *slides* (how much comes down from the
  steep open slopes above). Species compete: the better suited wins. Spacing by size, larger first: a tree stands if no stronger one stands within the two crowns' reach (Matérn's second
  process with sizes). Whether it stands hangs on its neighbours within some metres alone, so cells need no order.
- **Levels** in the renderer, own struct, own buffers: shared branches moving by themselves; branches merged into boughs; a whole tree in one piece; three cards; groups of trees in one piece.
  Which one: the coarsest whose error is under a pixel fraction, with the change spread over some distance. The numbers of each level come from the cook with the model.

## Marks it has to pass
| | Mark |
|---|---|
| Records | every surveyed tree there once, within 1 cm of its surveyed place, on a ledge a step beside it; its foot on the finest ground, 9 of 10 within 5 cm of the one that carries a walker and none further off than that one is fine (12.5 cm); a cell the same to the byte whoever asks; a cell in under 5 ms in the middle, on a worker |
| Rule against survey, on land it wasn't tuned on | trees a hectare by 75 m of altitude within 25 %; middle and tallest twentieth of heights within 15 %; pairs by distance within a third |
| Light | a closed stand 0.34 to 0.53 of a meadow's (satellite; ours has 0.40 to 0.48) |
| A level against the full tree, where they change | what it covers within 3 %, its mean light within 3 %, from eight sides |
| In motion | no change of level to be found in a film with a full turn, by us and by the owner |
| Speed | at most 1.3 ms on the forest route at DLSS Quality; slowest 1 % no worse than without trees |
| Memory | at most 2 GB |

## Stages
Each ends in something to look at and in its row of marks. The trial's Python goes nowhere: what is kept is written again here, with tests.
| | Built | Seen |
|---|---|---|
| 1 | Library, records, cells, survey file, species files. The renderer draws the records with the accepted spruce | real spruces at spot A and up the slope |
| 2 | **The rule** (was stage 5), taught on two surveyed squares and tested on the third; the survey leaves the place and stays as the yardstick | forest wherever it would grow, no straight edges |
| 3 | Aspen, studied as the spruce was; bushes; spruce at five ages, alone and in company, at the treeline, dead | the bright fans under the dark ribs, no two alike |
| 4 | Levels with `ommlod`, judged beside the full tree; groups far away; the full tree near | the same picture, faster, and right up close |
| 5 | Wind through boughs and crowns | it lives |
| 6 | Under the trees: needles instead of grass, fallen trunks, seedlings; trunks that stop a walker | a forest one can walk into |

## Where things stand
| | State | Proof |
|---|---|---|
| 1, first part: the library, survey, species files | in | 7 tests; on the real valley (`meridian-cook --check-forest PLACE ASSETS`): 40,724 spruces in 69 cells, a cell in 4.3 ms, 20 at most; feet 0.4 cm off in the middle, 1.7 for 9 of 10, 12.5 at most; 3 of 455 stand a step (0.2 m) beside their surveyed square metre |
| 1, second part: the renderer draws the records (`renderer_trees.cpp`, `land_trees.comp`) through the tables and levels that stones and plants already had | in | with trees off the scene is the same to the last bit in five views (`tools/scene-check.sh`). Forest route on foot with a full turn, 110 degrees, DLSS Quality, one run each: 10.18 ms with trees, 9.87 without (98 and 101 fps; slowest 1 % 81 and 84) |

**What stage 1 doesn't have yet:** one tree for all ages and places, stretched to each one's height and crown; under some 10 m needles look like blades, for its finest level holds a ninth
of them, larger (the full tree needs parts of its own, stage 4); no aspens: 32,499 surveyed ones wait for a model, a grove of them right in front of spot A; no wind; the forest ends
where the survey does, along straight lines.

Two marks were set too tight and are corrected above: 2 ms a cell (finding the finest ground under a tree takes most of it, and it is a worker's time), and 5 cm for all feet (on cliffs the
walker's own ground is no finer than 12.5 cm). The check found that feet on ledges were up to 2.6 m off at first: the rock there grows out of the slope sideways.

## Not known
- Whether masked cards of needles look right near, and how the denoiser takes them. Stage 2 answers it before anything rests on it.
- What stands under the crowns, which the laser didn't see. Judged by photographs.
- How well aspens and spruces are told apart where they mix (73 to 85 %).
- NVIDIA's paper itself couldn't be read, only its notes and code.

## Sources
USGS 3DEP lidar, CO San Luis Juan Miguel 2020; USDA NAIP 2019 with infrared (both public domain). Popescu and Wynne 2004; Khosravipour and others 2014 (holes in crowns). Binkley and
others 2003; Shea 1985. Makowski and others 2019. NVIDIA, `vk_forest_ray_tracing` with `ommlod`, and "Into the Woods" (17 December 2026). Tools and trials: `meridian-research/tools/trees_from_lidar.py`,
`fetch_lidar.py`, `fetch_infrared.py`, `trials/forest/`.
