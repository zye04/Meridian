# What grows where: plant cover (2026-12-24)

Status: **in, a first version** ("Where things stand"). The owner, on the valley from afar: "this doesn't look photorealistic AT ALL"; on this plan: "once again should be a engine
capability and not a hard coded tweak for the game". What is judgement and not measured says so.

## The fault
Open ground of ours is as even as felt. A surface or a plant asks whether its causes are met; where they are it stands with one share and one colour. Nothing competes, and the land's side to
the sun isn't a cause at all. Seen from above, light changes by 0.03 stops over 2 to 32 m; on a real open meadow by 0.11 to 0.14 (`trials/distance/meadow.py`).

## What makes the pattern in nature
- **Ecology** (Niwot Ridge, Colorado: Wieder and others 2017; Jay and others 2023): wind and shape sort the snow, snow and shape sort the water, and plants sort themselves along that: windswept
  stony ground, dry meadow, moist meadow, wet meadow, hollows where snow lies late, willows. They stand close together, over tens of metres.
- **Measured** on 1.5 x 1.5 km of real alpine meadow (infrared aerial photo, 1 m; `trials/ground/drivers.py`), how much of the greenness each cause explains on ground it was not fitted on:
  altitude 53 %, facing south 35, slope 23, gathering water 14, all together 55. The other half is patches, 4 to 64 m wide, strongest at 8 to 16 m.
- **The trial** (`trials/ground/rule.py`): two axes from the land's shape, seven communities competing on them, patches as measured. Tuned on one meadow, tried on another it never saw: light
  from the 10th to the 90th percentile spans 1.34 stops there (real 1.48, today 0.67).

## How others do it
Games (Horizon, Ghost of Tsushima, Far Cry 5) place by painted or computed maps of causes, as we do, with artists painting biomes over them. Research lets plants compete along moisture, light
and temperature (Cordonnier and others 2017; Gain and others 2017) and is the nearer model for us: nobody paints here. What is ours to add: one cooked map that every reader shares, near and far.

## The capability
1. **Two axes of habitat**, worked out from the land alone: *moisture* (water that gathers, hollows; less where the summer's sun is strong, on steep and on standing-out ground) and *exposure*
   (cold and wind: altitude against the place's treeline, ridges). The sun over a day comes from the place's latitude.
2. **Communities compete.** A place lists its covers: where on the two axes each does best, how far it stands other ground, how strong it is, what tint it gives to all that grows in it, how
   much soil it leaves open. Patches of the measured sizes shift the axes; the best suited takes a spot, with the second beside it at the edges.
3. **One map**, cooked, 2 m a cell, 32 bits: first and second cover, the first's share, open ground. `GroundCover` owns it.
4. **Surfaces and plants belong to covers**: `"covers": {"lush": 1, "dry": 0.3}`. None named: it doesn't matter to them, as for stones. A place without covers is as before, to the last bit.
5. Near things, the painted distance, physics and what comes later (sound, animals, footprints) read the same map.

No engine code names a plant, a cover, a place or a climate. A steppe, a moor or a jungle floor is another list.

## Marks it has to pass
| | Mark |
|---|---|
| A place without covers | the traced scene the same to the last bit in five views |
| Processor and graphics card | the same thing stands in every square (`meridian-cook --check-stands`) |
| Evenness, open meadow from above, against real | 2 to 32 m: 0.08 to 0.16 stops (today 0.03); 10 to 90 %: at least 1.0 stops (today 0.3, real 1.2 to 1.5) |
| On land it wasn't tuned on | within a third of the real one at every size |
| Near | patches seen while walking are different plants, not only different colours |
| Speed | no slower than 0.3 ms on the meadow route |
| Loading | the map cooked in under 5 s once, then read |
| The owner's eye | real beside ours, from afar and from above |

## Where things stand (24 December, night)
`terrain/plant_cover.h` (library `meridian_land`), `coverAt()` in `stand_place.glsl`, the lists in `content/places/`. Six tests.
| Mark | Result |
|---|---|
| A place without covers | every thing in the traced scene the same in five views; of the first surface's 1.6 million pixels 33 at most differ, by a tenth of a millimetre: the compiler rounds in another order |
| Processor and graphics card | no plant in the scene that the processor doesn't know, in two views of tens of thousands |
| Evenness, 4 to 32 m | 0.08 to 0.09 stops on the meadow it was tuned on (real 0.08 to 0.10), 0.08 to 0.12 on the other (real 0.09 to 0.13). **At 2 m still too even**: 0.065 and 0.058 against 0.100 and 0.083 |
| 10 to 90 % | 1.15 stops (real 1.12); on the other 1.47 (real 1.30) |
| Red against green | 4.5 and 5.6 (today's before: near 0; real 8.6 and 8.9): bushes, flowers and woods are missing |
| Speed, forest route on foot, one run each | 10.29 ms with it, 10.26 without |
| Loading | made in 1.8 s for 64 km2, once; 64 MB |
| The owner's eye | waiting |

The tints are measured (25 December): each cover sends back what the satellite saw on such ground on 8 September 2023, the day the rock's and rubble's colours are from. From above the greener half of our ground
has green to red 1.01 (real 0.93) and blue to red 0.46 (0.54); before it was 1.07 and 0.42, darker, and trees sank into it. Judged by eye: which plant belongs to which cover. The weights of the axes were found on one alpine valley: another climate may want others, and then they become the
place's data too.

## Not in it
Bushes and herbs with their own models (the communities will want them); streams' banks; snow that lies late as snow; animals' paths and burrows; the seasons, which would be another tint.

## Sources
Wieder and others 2017, JGR Biogeosciences, doi 10.1002/2016JG003704. Jay and others 2023, JGR Biogeosciences, doi 10.1029/2023JG007664. Cordonnier and others 2017, ACM TOG 36(4), HAL
hal-01518967. USDA NAIP 2019 and USGS 3DEP heights, public domain.
