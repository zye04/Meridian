# Terrain and ground as one (2026-12-23)

Status: **built in a first version, 22 to 24 December**; what was built, measured and dropped is noted under each part, and
the plan reads as it was written before. The owner has not accepted the look yet. Numbers marked
*guess* have not been measured by anyone we know of.

## What we want
Land that looks real while you walk through it: from the air, across a valley, at 5 m, at 1 m and
at your feet, for any landscape on Earth. Soil, stones, twigs, litter, moss and low plants belong
to it. Trees stand in it but are a topic of their own. The Napf goes; its data stays as a ruler.

## The idea
1. **The land knows what it is made of,** not only how high it is. Everything on it asks that one
   description, so everything has a reason to be where it is.
2. **It is grown from causes,** large to small. No noise standing in for a cause.
3. **Far is the average of near.** One look, seen from different distances, never two looks.
4. **Cost follows pixels,** not square kilometres.

## The description
Per cell: rock height, kind of rock, depth of soil, of loose stones and of sand, litter and humus,
moisture, water depth and flow. About 18 bytes.

| | cell | size | memory |
|---|---|---|---|
| whole land | 4 m | 16 x 16 km | 0.3 GB |
| around the player | 0.5 m | 4 x 4 km | 1.2 GB on disk, streamed |
| fine tiles | 12.5 cm | 256 x 256 m | 75 MB each |

Fine tiles for all 4 x 4 km would be 19 GB before packing, so they are made only where one walks.
Overhangs and undercut banks don't fit in a height: they become rock bodies of their own.

## Making it
**Decided by the owner on 2026-12-23: real land first.** A real place, chosen by eye from open survey
data (the USGS's 1 m heights are public domain); our own grown land second, held against it. Real land
is right by definition down to a metre or two, so all doubt sits where terrain fails: below that.
Both fill the same description, and stages 2 to 4 are the same for both.
The place, chosen the same day out of twelve: **Maroon Bells, Colorado** (39.085 N, 106.97 W), its shape
only; climate and plants are ours. USGS surveys of 2019 to 2024 at 1 m.

| stage | sizes | how | taken from |
|---|---|---|---|
| 1 Shape | 16 km to 4 m | real heights; or grown: rock rises, rivers carve, coarse first and then twice as fine each time; beds of hard and soft rock, so that cliffs and ledges have a cause | StreamPowerErosion, MultiScaleErosion (MIT) |
| 2 Cover | 4 m to 0.5 m | rock weathers to soil, soil creeps, stones fall and gather, water carries and drops sand, plants hold it | Oasis (MIT) |
| 3 Relief | 0.5 m to 10 cm | water at work in fine tiles: banks, rills, undercuts; then events that leave linked traces: a clod falls from a bank, leaves a scar, bares roots, buries its foot; a tree falls and lifts a mound beside its pit | the overhangs paper (MIT) |
| 4 Pieces | under 10 cm | stones, twigs, litter, moss and turf placed by the description, always the same in the same place, large before small; heaps settled by physics ahead of time | ours |

Stages 1 to 3 are made ahead of time by a tool, as the clouds are. Direction: grow many small
previews, pick one by eye, change a few plain settings (rock, climate, age, height), grow it fully.

What the code showed: the two shape programs know only a height, so rock beds and soil are ours to
add. Oasis works in cells of 1 m and stores heights in 16 bits, too coarse for tall land: ours needs 32.

## Drawing it
At DLSS Quality and 110 degrees a pixel covers 3 mm at the feet, 8 mm at 5 m, 3 cm at 20 m and
17 cm at 100 m.

| distance | ground | small things | grass |
|---|---|---|---|
| 0 to 8 m | triangles from 2 mm under the feet, twice as large each time the distance doubles | real pieces | real blades, moving |
| 8 to 100 m | the same, coarser | the larger pieces; small ones melt into the ground | small clumps with depth, cut out by opacity micromaps |
| beyond | the same, coarser | averages | averages; tall tufts and skylines stay |

- **The ground is triangles in nested rings, kept and not remade:** only what the walker newly nears
  is built. 1.6 million triangles leave 4 to 6 pixels between points, 6.4 million 2 to 3 (some 260 MB,
  *guess*). Both are tested. It replaces today's search through heights for every ray.
- **Grass:** about 2.4 million triangles in view for a full meadow, 4096 blades a square metre near.
- **The averages** are made ahead of time by path tracing the near ground from many directions of eye and
  sun: a single colour can't hold how grass looks with the sun behind it. Test: within 5 % where one
  takes over from the other, and no line to be seen moving.
- **Colours** start from measured values. Today the meadow at the feet is half as bright as the meadow
  200 m away.
- A scan of a forest floor already holds twigs and stones: under real pieces it needs a cleaned ground,
  or everything is there twice.
- Holes are cut in the ground where a rock body or an undercut bank takes over.

## Speed
Benchmark at Quality: 90 fps, 11 ms. Agreed with the owner on 2026-12-23: while experimenting and
building, a mean of 60 fps (16.7 ms) is the floor. This topic isn't closed below 90 to 120, which will
take savings all around the engine, not only here. Every step states what it costs.

## Order, and when to stop
1. **Speed test,** without any look: today's ground; then triangles, both finenesses; then with stones,
   twigs and frozen grass; then with wind. In the end all of it may cost 1.25 ms more than bare
   triangles at Quality; while building 3 ms. *Above that the method changes: a thin volume of
   vegetation over the ground instead of clumps is the next best.*
2. **The land in plain grey.** Real places to choose from, and one grown valley. Shown mixed, without
   labels. *Grown land waits as long as the owner can tell it apart easily.*
3. **The whole valley in its materials** (added 2026-12-23: the owner can only judge land that is
   textured, and textured to the same standard as its shape). See "Materials".
4. **One stream bank,** a few metres: soil, stones, roots, turf edge, at final quality, also straight down.
5. **One spot from five distances,** and the way between them.
6. **The walk:** 200 m, judged as video, against real footage.
7. **A very different landscape** through the same tools.
8. **Speed:** back to 90 to 120 fps at Quality, with nothing lost in the picture. Only then is it closed.

## Materials
The aim is a believable, photorealistic valley, not a copy of Maroon Bells (owner, 2026-12-23). Photos of the
place teach and check; they are never laid on the land.

1. **Colours from measurements,** without light in them: spectral libraries for rock, soil and plants, held
   against photos of many places. No tint to suit one view.
2. **What lies where comes from causes:** beds of rock through the whole mountain, scree under the
   cliffs it fell from, soil where it can stay, meadow where there is soil and water, gravel where the
   stream drops it. Slope alone can't decide: in an aerial photo of the valley (USDA NAIP, 2023, 0.3 m,
   public domain) meadow and rock lie on much the same slopes, 7 to 39 and 10 to 50 degrees by a rough
   sorting of colours.
3. **Relief is relief:** what a surface scan knows of height becomes the ground's triangles near the eye,
   and gloss and shade further off, by the same numbers.
4. **No visible repeats,** near or far, and no line where one kind of ground meets another: they meet as
   in nature, by grains, tufts and patches.
5. **One look at every distance,** as for the shape.

6. **Every asset earns its place.** What the project holds so far, trees included, are placeholders
   (owner, 2026-12-23): none is kept for being there. Few and excellent, each measured first (light left in
   the colour, true scale, finely stepped heights, nothing that repeats visibly), then judged by eye in the
   valley beside the others.

What a third report by Astra added (`~/Projects/dev/meridian-research/astra/materials/report.md`):
- **Six surfaces:** main rock, a second rock, scree, dry soil, dark soil under the meadow, stream stones. No
  surface of grass: grass is plants. List: `~/Projects/dev/meridian-research/materials/shopping-list.md`.
- **Give the valley a history first** (which rocks, how they tilt, where stones fall, old floods): it decides
  what lies where, in this order: bare rock, fallen stones, soil, the stream's work, plants.
- **The sizes between centimetres and a metre** are what most ground lacks: loose stones are pieces of
  their own, not pictures in a surface.
- **A surface made once around the walker and kept,** in nested squares like the triangles, some 850 MB in all;
  its cost (0.5 to 1.2 ms) is an estimate nobody has measured.
- **Roughness grows as relief gets too small to see,** or gravel turns shiny in the distance.
- Fallback: a surface prepared ahead of time at 4 to 16 cm, with fine relief added while playing.

Judged from the air, across the valley, at 5 m and at the feet, in high and low sun, beside real photos.

### No scan is ever big enough: how repeats go (2026-12-23)
No scan has the size a landscape needs, so hiding repeats is the engine's own work (owner, 2026-12-23), one
system for every surface. A scan is judged after it, not laid side by side. Tried outside the engine on a
red rock (2 x 2 m) and a grey one (5 x 5 m), both of them Megascans:

- **Copies faded into each other** (hex tiling, common in games): the grid goes, but it blurs, and the few
  big cracks of the red scan turn up everywhere.
- **Pieces cut together where they match:** crisp, good on the grey rock, false cracks on the red one.
- **Chosen: the structure is made, the scan is only its skin.**
  1. Large forms come from the land: flat faces that meet at angles, gullies along the long cracks, places
     where slabs fell. How broken the rock is changes over tens of metres. Without that a cliff looks
     like masonry from afar (the owner saw it at once); smooth forms look like muscles.
  2. Beds, joints and blocks as relief, by a recipe for each kind of rock.
  3. Each block carries its own piece of the scan, so cuts fall into real cracks. The scan gives relief up
     to a hand or two wide and colour without its broad patches; what catches the eye is chosen seldom.
  4. Weather over it: streaks of water, pale patches, dust on ledges.

  All of it depends on place alone: any part can be made at any time and comes out the same.

Likeness of a 12 m red wall to itself, shifted (1 is a copy), before the large forms were added: 0.97 repeated,
0.16 with the method, 0.14 for its bare shapes without a scan: what is left is the beds.

Open: cost on the graphics card (nothing measured); undersides and sides of blocks, which a relief can only
stretch and real rock bodies must give; colour against measured rock (the red one is too orange); fine
detail from the full scans (EXR); the same idea for scree, soil and stream stones, built of stones and
clumps in place of blocks. Tools: `~/Projects/dev/meridian-research/tools/rockwall/`, `norepeat.py`,
`likeness.py`.

## Step 1, the speed test: passed (2026-12-23)
On the old meadow, with stand-ins that aren't meant to look good (`ground-test.parts`,
`renderer_ground_test.cpp`): a run of 20 s around one spot, mean ms of the GPU, every frame counted.
Repeats agree within 0.03 ms.

| what is there | Quality | 1 % low | native |
|---|---|---|---|
| before the test was built in | 11.15 | 77 fps | |
| today's ground, searched through heights | 11.25 | 73 to 75 | 20.61 |
| ground as 7.6 million triangles, 2 mm at the feet | 10.29 | 80 | 18.64 |
| and 100 000 stones and twigs, grass standing still | 10.73 | 78 | |
| and the nearest 8 m of grass in the wind | 11.44 | 74 | |
| and as much new ground as a run at 5 m/s needs | 11.69 | 72 | 20.31 |

- Triangles are 1.0 ms faster than the search at Quality and 2.0 at native, so the ground's
  detail is all but paid for.
- Everything on the ground costs 1.15 ms over bare triangles, 1.40 while running: about the 1.25 set.
- The fine rings (7.6 million) cost 0.35 ms more than the coarse ones (1.9 million), with all else in place,
  and are still faster than today's ground: the fine ones it is.
- Of the wind's 0.7 ms some 0.6 go to bending 1.3 million triangles anew: the first place to save.
- 650 MB for all of it.

Checked with Vulkan's validation and synchronization layers: no errors but two inside DLSS's own images
(known: backlog, "NGX write-after-write"). The project's tests pass.

Not in it: textures and real materials, more than one kind of ground, making the new ground's shape
(only its structures are timed), trees' roots, water, and motion judged by eye.

## Maroon Bells in the engine (2026-12-23)
8 x 8 km at 1 m, no holes or seams, floor set to 850 m: `assets/terrain/maroon-bells-1.height`, made by
`~/Projects/dev/meridian-research/tools/`. Look at it with

    ./play.sh --terrain assets/terrain/maroon-bells-1.height --placement off --path-tracing on \
      --dlss-mode quality --set ground-test.parts=64 --camera 450 1147.3 -260 1.8 0.12

- The height file holds 16 bits: steps of 2.3 cm over this land's 1512 m. The new description needs 32.
- 4.6 % is steeper than 60 degrees: there the sheer faces smear, as expected, and need rock bodies.

## First rock in the engine (2026-12-23)
A real cliff of some 150 m on the west side of the valley wears the made rock: `ground-test.parts` 128 (192
with the land in grey). Look at it with

    ./play.sh --terrain assets/terrain/maroon-bells-1.height --placement off --path-tracing on \
      --dlss-mode quality --weather fair --sun 0.87 0.47 -0.12 --set ground-test.parts=192 \
      --camera -1388.3 1804.6 -25.5 -1.366 0.543

- **No asset or place in the engine** (owner, 2026-12-23): it knows recipes, scans and stands
  (`terrain/rock.h`). The data: `assets/rock/*.json` and `*.surface`. Checked with a second rock by changing
  data only. (The list of stands is gone since: see the next section.)
- Rock shows where the land is steeper than some 45 to 57 degrees, and sinks under it elsewhere.
- **Sides are surface, not stretch.** A face pushed outwards stretched its texture over the sides of blocks
  (the owner saw it at once). Now the triangles are a net over the solid behind the face, and sides wear
  the scan as seen from the side, with its relief.
- Triangles of about 4 pixels, texels of about 1, in tiles that halve toward the eye.

Mean ms of the GPU, Quality, 6 s standing still:

| where | without rock | with rock | triangles | memory |
|---|---|---|---|---|
| foot of the cliff | 7.77 | 7.88 | 1.2 M | 0.15 GB |
| a few metres from the wall | 7.44 | 7.76 | 13.8 M | 1.1 GB |

Not good yet: making it takes 5 to 23 s on the processor, all at once, when the camera has come to rest,
and the picture stops meanwhile. **Next: made on the graphics card, nearest first, kept and
streamed.** Then: whole mountains instead of one stand, colour against measured rock, the rim where
rock meets land, finer cracks as beads up close, 2 GB at arm's length. Benchmarks in motion wait for streaming.

## The valley in its materials, first version (2026-12-23)
(At that time `ground-test.parts` 384; now it is on by itself where a terrain has a `.ground.json`: `land.on`.)
Look at it with

    ./play.sh --terrain assets/terrain/maroon-bells-1.height --placement off --path-tracing on \
      --dlss-mode quality --weather fair --sun 0.87 0.47 -0.12 \
      --camera -1378.5 1796.9 -12.7 -1.115 0.342

- **Causes** (`terrain/ground_cover.h`), from the land alone, for 8 x 8 km: how steep it is, where
  rubble falls and rests, where water gathers.
- **What answers to them** is data: `<terrain>.ground.json`. Here red ground everywhere, earth where it is gentle
  (darker where water gathers), scree under the cliffs in the colour of their rock, bare rock where it is steep.
- **Rock stands by itself** on all steep land within 380 m, in walls that look eight ways, cut into blocks
  fixed in the world; one set of beds runs through the whole land. Pushing rock upwards from the ground was tried
  and melts it.
- **Loose ground** within 90 m has the scans' relief, in pieces turned freely; where two meet the higher
  grain wins.
- **From afar** the land is the average of the same materials, and rock shows its beds.
- **Colour:** the scans may be given another average. Since 2026-12-24 it is a measured one: docs/decisions.md, "The land's
  colours are measured".

Mean ms of the GPU, Quality, 6 s standing still:

| where | grey land | filled | triangles | memory |
|---|---|---|---|---|
| from the air | 10.12 | 10.08 | 0.7 M | 0.15 GB |
| foot of the cliff | 7.51 | 8.80 | 27 M | 2.7 GB |

Not good yet: some 30 s to make it at the foot of a cliff, the picture stopped meanwhile (next: on the graphics card,
streamed); no plants, so gentle land looks like desert; no loose stones and boulders as pieces of their own; scree is
flat in the middle distance; beyond 380 m rock is only shaded, and the change may show in motion;
colour only judged by eye.

## Made while playing (2026-12-23, night)
The owner: having to wait 10 to 15 seconds for full quality makes no sense, in play or in debug views. The
speed test is gone; rock and ground have a system of their own (`renderer_land.cpp`, `shaders/land/`).

- Ground and walls are quadtrees of tiles that halve toward the eye. The GPU makes a tile's points; its
  corner depths come back two frames later; threads beside the frame lay the net of triangles; the
  GPU gets them, the texels and a structure, which later shrinks. **Nothing waits.** Until a tile is there its
  parent is shown, before that the land as from afar. What was made is kept while there is room.
- The CPU's version of the recipe stays, as the yardstick: `land.check` compares both. They differ by 0.12 mm
  in the middle and 1.2 mm at 99 of 100 places: what 32-bit numbers can say 1800 m up.
- `land.wait` makes everything before each picture, for captures.

A route at the foot of the cliff, every frame, Quality, 2560 x 1440 (walk 1.5 m/s, run 6 to 7, a full turn in
4 s, jumps of 1.8 km, flight at 20 m/s):

| | mean ms | slowest frame | GPU for new land | sharp again after |
|---|---|---|---|---|
| walk | 9.7 | 15.3 | 0.5 | |
| run | 9.9 | 13.7 | 0.7 | |
| turn | 10.2 | 14.3 | 1.0 | |
| jump away | 8.6 | 12.0 | 0.1 | 0.2 s |
| jump back | 9.7 | 15.8 | 0.8 | about 1.4 s |
| fly | 8.7 | 12.7 | 0.4 | |

Before: some 30 s, the picture stopped. 2000 to 3500 tiles a second.

**Not for one machine** (owner, 2026-12-23). Memory: a fifth of what the GPU has, or `land.memory`; when it is
full the longest unused goes, then everything gets coarser. Time: measured per tile, `land.budget`. Threads: half
of those there are, behind the frame's. No extension beyond plain ray queries. Tried with 1 GB and four
threads: no frame over 24 ms, but up to three times too coarse; a third of that gigabyte is maps
and scans that don't change. On other makers' cards nothing has been tried.

In motion, filmed at the game's own speed (`--film`) and searched for patches that jump: running past
the cliff, streaming shows no more of them than waiting for every piece does. A review by Astra
(`meridian-research/astra/next/streaming.md`) found what the tests now hold: nets of neighbours that
didn't meet at steps (up to 9.6 mm), a queue one oversized piece could stop, numbers taken before they
were known to be any. Slivers of surface too thin for their size stayed bare for good; finer ones replace them.

Open: the smallest cards; AMD and Intel untested.

## What stands on it (2026-12-23, night)
- **Streams are a cause of their own.** The land is flooded from its edge, lowest place first, so that
  every pit drains over its lowest rim; what a place drains makes its stream's width. 4 s for 16 million places.
- **Stands** (`stands` in the `.ground.json`): stones and plants, a kind each with its models, spacing, size,
  causes and groups. `land_stands.comp` goes through the squares around the eye every frame; the place alone
  says whether something is there, which, how large, which way. Nothing is kept or loaded, so nothing comes
  late. Large things are seen from afar, small ones from near. 120,000 of them cost 0.6 ms to place.
- **Painted beyond.** Where they are too small to be there for the rays, the far view asks the same question
  (`stand_place.glsl`) and paints each at its place, then the share of ground they cover. Drifts of greener and
  drier growth are the same near and far.
- **Stones out of the rock's recipe** (`meridian-cook --stones`): blocks between beds and cracks with broken
  corners, wearing the scan; close up the scan's grain is added at its true size, however large the stone.
- **Scans**: photographed shade in hollows is taken out, or it is dark twice. Heights from the 8K EXR in place
  of 256 steps: the edges of forms under 1 cm were some 40 % too soft. Same memory.
- **Soil and growth have little shine** (`landSolid`): towards a low sun the smooth model made meadows white.
- **Plants have no detail levels.** Their simpler shapes are large cards with much empty space, and rays pay for
  every one they pass: the finest alone are faster (12.2 against 13.7 ms) and don't pop. Stones have three.

## Vegetation, blending, every machine (2026-12-23, 05:20 to 07:00)
- **Nothing was gathered over time on plants**: three lines left of the first speed test reported a plant's own
  place as its motion, so the denoiser threw its history away. Flicker with a still camera: 10.6 of 255 before,
  0.6 after. How to find such a thing: film a camera that doesn't move (`--film`), and `--capture-guides`.
- **Light through leaves**: 0.45 to 0.6 of what they reflect (measured blades; the packs hold an artist's weight, 0.05).
- **From real to painted, unseen.** At the end of a thing's range each of four kinds of rays (mask bits 0x10 to
  0x80) sees it or its painted likeness, never both, never neither (`seenBy`). The painted one has its shape's own
  colour, stands up (hides what is behind it), casts a shadow away from the sun, and answers the sun as the real
  ones do (`growthShine`, with the hot spot opposite the sun). The same meadow real and painted, in five
  directions to the sun: within 10 % in every colour. With real plants twice as far there are as many jumps from picture to picture.
- **Wind** leans whole tufts about their foot (`stand_wind.glsl`); last frame's lean is the same function of last
  frame's wind, for true motion vectors. Up to 90 m.
- **One edge for ground and growth** (`raggedCauses`). Large stones clear what is under them, and gather small
  ones and higher grass beside them (`by`, `beside`). Soil creeps up stones, dust and moss lie on them (`soilOn`).
- **Fitted to the machine**: `land.fps` (72) lets things reach 0.4 to 1.5 times as far as measured GPU time allows;
  room for 128, 256 or 512 thousand by the GPU's memory, and when it gets short all reach less far instead of some
  being missing; two sevenths of the GPU's memory for tiles; all threads but two, at lower priority.
- **Opacity micromaps** (`renderer_micromap.cpp`): the GPU knows which parts of a triangle are leaf. Every ray hits
  the same as without (compared pixel by pixel), 0.9 ms less in the meadow. Inline rays use them only if the shader
  says so (`gl_EnableOpacityMicromapEXT`, VK_KHR_opacity_micromap): hence the `_maps` shaders. Off with
  `MERIDIAN_NO_MICROMAPS=1`; without the extension every leaf is tested as before.
- Tried and dropped: leaves tested at the texture level of the ray's width. It calmed nothing (7.4 against 7.5) and
  cost 0.5 ms: meshes that follow the outline of blades lose them in coarser levels.

Measured (RTX 4080, 1440p, DLSS Quality): meadow 13.4 ms walking, 13.8 turning; river 14.9; cliff 11.7. The
cliff was 10.4 before soil, dust, gravel and the unseen change.

Open: no water; no trees; far sunlit slopes turn yellow when the eye is used to shade (tone mapping); 12 s to work
out what lies where at every start, which could be kept on disk; small notches along sharp edges of large stones;
slopes don't yet know sun side from shade side, nor hollows from crests; dots in clouds that come into view in a
fast turn; AMD and Intel untested. Research: `meridian-research/neon/next/` (light in vegetation, unseen changes,
meadows at a distance); placement, scaling and a review by Neon or Astra wait for their quotas.

## Land without ranges (2026-12-23, midday)
The user walked through it at 110 degrees and saw three things: smeared ground, no detail behind the grass, and detail
that changes on hills and cliffs. All tests so far had been filmed at 75 degrees, which hides the first and the third.
- **Texels for the edge of the view, not its middle.** Beside the middle a pixel covers a smaller angle; at the edge of
  110 degrees a third of it. Tiles are sized between the two (`recordLand`), with 8 texels a cell instead of 4, and
  level ground is no longer made coarser. Room for it: texels in blocks of 4 x 4, 1.5 bytes each instead of 8 (`land_tile.comp`).
- **No ranges.** The ground's own relief ended at 90 m, the rock's at 380 m. Tiles now go to the horizon: every
  doubling of the distance costs as many tiles as the last. Beyond the walls the land itself carries the same
  rock at the same places (`rockFromAfar`). With tiles everywhere, rays that hit one needn't march over the height map: 1 ms less.
- A tile that is missing is no longer covered by one more than 6 times too coarse: once the whole land was.
- **Plants beyond the traced ones stand.** They were painted as soft discs, which perspective drew into brush strokes.
  Now the ray walks over the squares of their grids and meets an upright round of leaves where the real one would be
  (`meetStands`), and the sun is dimmed by the leaves on its way (`leavesOn`). Real against met, five directions
  to the sun: about 10 % apart at the last check, then scaled by that. The slope must be the land's, not the pebble's, or a stone shows several times over itself.
- **`meridian-cook --carve`**: water cuts chutes and lays fans, massive beds stand out of cliffs as walls. The
  laser-scanned heights already hold most of this; what was lost, was lost in drawing. Ledges on rubble slopes look like contour lines: only from 40 degrees up.
- **Rubble** keeps to the steepest ways (its share goes with the 5th power of the fall) and is paler than the cliff it
  comes from, as in the aerial photo of the place.
- **Shimmer and smear, measured.** The same places filmed while walking and settled (`truth.sh`): in motion the denoiser
  keeps 70 % of the sharpness. Presets D and E keep 40 to 55 %; two rays a pixel change nothing; native resolution
  keeps 81 to 87 % for 50 % more time. Neither bounced light nor the hand-over adds flicker: it is single blades thinner than a pixel.
  Those now share how they face the sun (10 to 20 % less flicker), and `path-tracing.motion-sharpness` gives back some of what motion takes, at the price of some of that again.
- Tried and dropped: thin blades in the average colour and direction of their tuft. Calm, but dark and dull.

Measured (RTX 4080, 1440p, DLSS Quality, 110 degrees): walk 14.7 ms, run 13.8, turn 14.3, river 15.0. Sudden changes on the far
land while running over the meadow: at most 2.6 of 255.

**Wrong, found the same afternoon by the user:** walking up to a cliff there is pop-in everywhere. `rockFromAfar` gives land a relief from a
texel width of 2 to 4 cm up and none below, so its shape changes by metres with the level of detail; walls and the ground behind them don't
agree; tiles swap in one frame; far plants change size with the pixel. The counter of jumps didn't notice. A surface must be the same at every level but for its sharpness.

Open: thin blades still flicker; one cleft whose walls are drawn out into streaks; specks where a ridge uncovers bright clouds in a fast turn; no
trees and no water, by far the most of what the aerial photo has and we don't.

## One surface (2026-12-23, afternoon)
The rule: **the land has one shape. A coarser level is the finer one without what its triangles can't show.**
- **The test came first:** `land.coarser` makes every tile so many times coarser, `--capture-surfaces` writes how far each pixel is,
  `tools/land-levels.py` says how many pixels the surface moves from one level to the next. The land of midday failed it by 15 pixels at the cliff.
  The same is a unit test on made-up hills ("land: the same shape at every level of detail").
- **Rock stands out of the land's own tiles** (`LandFrame`, `GroundCover::at`, `groundAt`): a tile is a height over the smooth land, along the way things
  stand out there: up on gentle land, level on steep, so that ledges lie flat. Rock and soil are one solid, the higher is seen. Every bed breaks off steeper than
  the slope (`upright`): without that, layered rock on a slope looks like pillows. Gone: the walls, their sheets and search, `rockFromAfar`, the ranges.
- **Filtered:** heights have levels (`HeightLevels`, the height texture's own); a triangle's corner is the mean of 25 points around it.
- **Tiles split by what was measured on them:** how far the smooth land under them is off (0.4 pixels at most) and how much a slope draws their texels out. Rock's
  edges don't count: an edge stays one at any size, and asking for it filled the memory.
- **Swaps dissolve:** four kinds of rays take over the newest choice of tiles in turns, 3 frames apart; a pixel's kind is chance, not a pattern
  (DLSS-RR Integration Guide, 3.5). A tile that comes late dissolves in the same way. Something coarse always covers the land.
- **The yardstick works again:** `land.check` at the cliff: 0.001 mm in the middle, 0.24 mm at 99 of 100 places. It had been 3.6 m, as the rock from afar was only on the GPU.
- **How many tiles a frame** follows the measured time, more the softer the picture is. The old way got stuck at 3 a frame.
- **Rays to the sky no longer test the height map** where tiles cover the land. They met it from below and came back black: slits on the ground, black sides of blocks.

Pixels the surface moves at a swap (1440p, 110 degrees, no plants; half of it / 99 % / 99.9 %): cliff 0.05 / 1.1 / 2.6, 10 m from the rock 0.12 / 1.6 / 3.8, rocks 0.04 / 0.8 / 1.7,
meadow 0.05 / 1.0 / 1.9, river 0.05 / 0.8 / 1.5; on rubble under a high wall 0.27 / 3.0 / 4.9. **The aim of 99.9 % under one pixel is not met.** What is left are edges of rock and stones finer
than a triangle.

Mean ms (RTX 4080, 1440p, DLSS Quality, 110 degrees, `land.fps=0`): up to the cliff 14.1 running, 11.8 walking, 13.4 turning at the wall, slowest 1 % 16 to 18; the meadow's route
13.4 walking, 14.3 running, 15.1 turning, 15.4 at the river, slowest 1 % 16 to 22.

Open: relief finer than a triangle still has no depth and no shadow; plants still shimmer; soil folds and streaks a little where it goes under rock; shaded sides of rock are very dark;
after a fast turn or a jump the picture is soft for a moment.

## Triangles don't decide what is seen (2026-12-23, late afternoon)
The user, on the film of "One surface": at the top of the cliff's right half "we can see the detail increase very noticeably"; and the cure "needs to live at the engine
level". Followed picture by picture: two dark holes in the rock turned into one long slot within a quarter of a second.
- **Why the test hadn't seen it:** it took the mean of a whole picture. The eye finds the one place that changes. `tools/land-levels.py` now looks for the worst patch of
  48 pixels: 17.7 of 255 there, and its own noise is 2.7.
- **What it wasn't:** another shape, or a late tile. The heights at that slot are the same at five levels, to the centimetre. But rays met triangles, and coarse triangles have no slot
  and no lip that shades it. As long as triangles decide, their every change is seen.
- **Relief** (`land_relief.glsl`): every texel has a height (2 bits between two ends a block of 4 x 4, 8 bytes a block), and triangles only say where to look. The eye's ray walks over the texels to the
  surface; the sun's and bounced light walk out over them. Under a pyramid of greatest heights (4, 16, 64 texels, all) a ray crosses in one step what it stays over, so it may go far and misses nothing
  (maximum mipmaps, Tevs et al. 2008). This is also the small relief that looked flat: pebbles, cracks and ledges have depth and shadow. Screen-space contact shadows aren't needed for the land.
- **Detail comes in four steps a doubling of the distance,** one for each kind of rays, not all at one distance.
- **Tiles are sized by their steepest parts** (97 % of their surface), by what was measured on them.
- **Memory** follows what is needed, not what is stored: it used to make everything coarser and never came back. Three eighths of the GPU's memory. Flat tiles take a fourth or a sixteenth of the
  triangles: what they lose, up to two texels, the texels have.
- Learned on the way: a step limit in texels is tens of metres far away (bound it in metres); by a tile's edge light must start clear of the neighbour, whose texels may be larger (dark lines along the borders);
  an upright face is a texel wide and a stair, so its direction comes from the triangles' heights, each the mean of many texels (stripes).

A swap of a quarter of a doubling, 1440p, 110 degrees, no plants: 99.9 % of the surface moves less than 0.9 to 1.1 pixels at the cliff, the meadow and the river, 1.4 at 10 m from the rock. Worst patch 1.9 to 3.6
of 255 (the test's noise is 2.7), 4.9 at 10 m from the rock.

Mean ms as played (`land.fps` 64): to the cliff 15.1 running, 14.0 walking, 15.0 turning; the meadow's route 15.4 to 15.9, 16.8 at the river; slowest 1 % 17 to 21. The relief is 1.6 to 2 ms of it
(`land.relief` off for slower machines; then changes show again). **The plants pay for it:** at the river the regulator lets them reach only 0.4 times as far.

Open: speed (90 is far); plants shimmer; soil folds a little where it goes under rock; shaded rock is very dark; specks where a ridge uncovers clouds in a fast turn; stones that stand on the land still change
their own levels at once.

## No transition at all: stones (2026-12-23, evening)
The user: "absolutely no transition, no matter if it is lod, sharpness, shadow or whatever". So the bar is no longer "the same shape, only sharper", but that no picture differs from one with everything at its finest.
- **The cliff nearly meets it.** On film, running up to it, it is as sharp as a still from the same place (100 to 105 %). Against land twice as fine it keeps 85 % of the detail of one pixel, 94 to 95 % of two, all from
  four on, at two places 20 m apart: a little soft everywhere, not a step. (Measured in a window of 1269 x 1388, where twice as fine has room. At 1440p it doesn't: the regulator takes it back, and the comparison says
  nothing. Look at "times coarser" in the log.)
- **A test on the film itself** follows every patch from frame to frame and looks for sudden changes of any kind. It found what no test had looked for: whole stones turned darker or lighter within one frame.
- **Their shade was drawn anew.** It came from the bits of where the mesh is, which differ from level to level. Now each thing has its own number (24 bits in its record in the traced scene), for as long as it stands.
  Wind re-drew the plants' shade in every frame too, up to 15 %; the denoiser had hidden most of that (patches of 8 to 16 pixels flicker a fifth less, single pixels the same).
- **When a stone turns simpler is measured, not set.** `fine` is gone from the land's file. On loading, the engine measures how far each level strays from the finest one (`strayFrom`, 995 of 1000 places); a level is seen only
  where that is under a fourth of a pixel. By hand it had been about a pixel. The four kinds of rays turn one after another.
- The whole picture against every stone at its finest: worst patch 0.6 to 1.0 of 255 at three places (noise 0.3 to 0.4); a level too simple had been 8 to 9, two levels 14 to 23. No cost to be measured.

**Still a transition: plants** (cured below). Where real ones give way to painted ones the picture changes by up to 14 to 16 of 255 a patch, the painted meadow is brighter and coarser, and the regulator moves that edge. And at walking
pace the meadow keeps 82 to 87 % of its sharpness. Tried and dropped: calmer guides for the denoiser (one normal, one colour, one roughness a tuft) made it softer, 67 to 80 % in the middle distance.

## Where plants give way to painted ones (2026-12-23, night)
- **The painted ones weren't the fault, how near they began was.** Begun far off they match real ones (light within 1 %). The regulator held the frame rate by drawing them nearer, down to 0.4 times: there a tuft is some 20 pixels
  wide, and up to 40 % of the patches at the far end of the meadow were off by over 4 of 255, the texture up to 60 % too coarse. And it saved nearly nothing: 0.3 to 0.8 ms from a fourth of the reach. Painted plants cost the
  rays more than real ones; what real ones cost is putting them into the traced scene, some 0.5 ms for 100 000.
- **One rule for all things:** they are there until they are 5 pixels large, by their own measured width or height. `seen` is gone from the land's file, `land.fps` from the settings.
- **Only what is in view is put into the traced scene,** and what may throw a shadow into it (its length by the sun's height), and what is near the eye (14 m and 20 times its size, for bounced light).
  With a sun 13 degrees high this changes the picture no more than a second capture does (0.3 of 255).
- **The reach doesn't follow the frame time.** Only the room for them, and `land.things` (2.5 ms for putting the traced scene together), can shorten it, slowly.
- Against plants there 2.3 times further, wind off, three views: no patch changes by more than 1.4 of 255 (11 to 16 before). Running through the meadow, against stills with all plants real: detail at the far edge 105 % (139 % with
  the old reach), 2 % of the patches off by over 4 (13 %).
- Mean ms as played: to the cliff 15.1, 13.8, 14.4; meadow 15.4, 15.7, 16.0; river 16.9, now with 81 000 things and not 17 000. Slowest 1 %: 17 to 22.

Open: in motion the meadow keeps 88 to 93 % of its detail from the feet to the middle distance; specks where a ridge uncovers clouds in a turn; the exposure trails a turn; what a painted plant looks like (`look`, `wide`, `dense`) is still
written in the land's file, measured by a script, and should be measured on loading as well; nothing in the engine holds the frame rate now but the budgets of its parts.

## What the user saw in play, and why (2026-12-23, late)
- **Ledges seen from above are streaked and bristly.** Rock is heights along one direction; the top of a ledge runs along it, so one texel is drawn out over a metre. The relief walk then cuts grooves between them. Never seen before because every
  test looked from below. `landTexel` wears the scan from the side there, but over the texel's own colour, and the shape is still the texels'.
- **Painted plants match only at eye level on flat land.** From above, up to 70 % of the patches are off by over 1.5 of 255, the worst by 13; and they keep a hard grain of a pixel at every distance (`leaf`), so far slopes look too sharp.
- **Near plants are soft:** against the reference 51 % of the detail of one pixel is left in the middle distance, 74 % near (DLAA: 68, 95; four times the rays: 60, 79; every blade in its own light: 56, 77). From four pixels on nothing is missing.
- **The light in the small relief of soil and rock is right:** within 1 to 5 of 255 of the reference from the darkest to the brightest parts, at two places by the cliff, at DLAA. (Both have the same shapes: what isn't there as relief is missing in both.)
- Soil ends on rock as a thick round lip: `groundAt` takes the higher of the two.
- The reference tracer (`--reference`) saw most tiles of the land not at all, since it had none of the four kinds of rays. It has now, with the plants, and with none of the played tracer's short cuts (`PATH_TRUTH`).

## Ledges seen from above (2026-12-23, late)
- **Heights in blocks of four steps can't hold a jump.** Where a ledge of 1.5 m lies within a block of 4 x 4 texels, all was rounded to half a metre: bristles, grooves, square holes. Such a block now says **where the edge runs** (land_tile.comp
  `packStep`): how far along on five lines, up to two texels beyond the block, so that its neighbours say the same; which way it goes, found by following it over up to 17 lines; the height and the direction of both sides, and each texel's
  difference from its side. In the same 32 bytes. The recipe tells how far on the next seam is, so the edge lies between texels where it belongs.
- **The face between the two sides** (`reliefStep`) has its own direction, and wears the rock's scan at its place in space, in the tint of the rock it is of. Nothing is drawn out.
- Learned on the way: four texels give no direction (the face is a metre for a texel of the edge: stripes in a low sun); lines cut off at a block's border leave fins that throw bars of shadow; a shader's cost was mostly the same code
  copied in many times (`[[dont_unroll]]`, one way to read a height: 2.3 ms became 0.3 to 0.6).
- Shape between levels as before (99.9 % within 0.9 to 1.4 pixels). Looked at from above at the cliff, and at six steep places high up chosen by chance.
- **It costs 0.5 to 1.4 ms:** to the cliff 15.9, 14.8, 15.8; meadow 16.0, 16.2, 16.5; river 17.7. To be won back.

Open: two ledges within one block are still rough (fine combs on thin beds); teeth at the foot of walls the sun grazes; the tops are bare and clean, real ones carry rubble and dust; soil still ends in a thick lip.

## Plants from afar, measured (2026-12-23, night)
- **On loading, every plant is measured** (`farShape`): how much leaf by height and distance from its middle (8 x 8), which way its leaves look (the mean square of their directions along up), their colour by height, how much light goes
  through them, what they cover from above and from beside. `look`, `looks`, `wide` and `dense` are gone from the land's file.
- **A ray of the eye integrates through that** (`throughPlants`), front first, with no dice for what is there: a tuft grows soft by itself as it gets small. Only which of the places it sees is shaded, is chance, as with real blades.
- **How leaves send light on follows from their directions** (`farShine`, `farGloss`: closed forms, exact for leaves that look every way), half of their other light comes from below. The fitted curves (`growthShine`, `stoodShine`) are gone, and
  so is the shared light of near blades (`bladeShare`): every blade has its own.
- **Real things far away had no shadow at their foot.** Light starts 3 to 12 texels over the ground, clear of its triangles; at 60 m that is higher than grass. A short ray from the ground itself now asks for what stands there (`sunSeen`).
  Found because the painted ones, by physics alone, were darker than the real ones.
- In the reference tracer, painted against real, from above, two views: light 0.97 to 1.03 (0.83 to 0.94 at first), detail of a pixel 0.78 to 0.92. As played, from above, 5 pixels: 32 and 53 % of the patches off by over 1.5 of 255, the worst by 6
  and 9 (62 and 57 %, by 12 and 9, before): what is left is mostly how the denoiser draws the real ones.
- A table over the rock's scan was read past its end where a scan is smaller than 256 texels: a test failed now and then.
- **Cost: 1 to 2 ms** (to the cliff 17.0, 15.2, 16.2; meadow 17.9, 17.8, 18.3; river 19.5; from above, all grass, path tracing alone takes 10 to 11 ms). For the performance pass.

## Near plants, crisp (2026-12-23, night)
- **What they look like is right:** scaled to blades as wide, a real meadow has 0.07, 0.29, 0.88, 1.85, 3.21 times its mean light from its darkest to its brightest parts, ours 0.08, 0.30, 0.87, 1.84, 3.24 in the reference tracer; saturation 0.72 and 0.71.
  As played the finest contrast was 0.25 for 0.30 (the photo 0.34): lost in the denoiser and the upscaler.
- **Tried and dropped:** 2 and 4 rays spread over a pixel, their guides averaged (softer: 60, 47, 41 % of the detail of a pixel, at twice and four times the cost: the upscaler lives on single points that move); textures read for the picture
  that is seen (60 to 61 %); the denoiser's presets D and E (worse than F, at rest and in motion).
- **What is missing is given back** (`path-tracing.sharpness` 0.4 at rest, `path-tracing.motion-sharpness` 0.8, tonemap.frag), as much as the reference says, less the closer to full size it renders: contrast 0.29, detail of a pixel 73 to 93 %
  (60 to 79), moving 93 to 96 % of a settled picture (82 to 84). Free. Shimmer grows by 4 %.

## Where soil meets rock (2026-12-23, night)
- **In the photographs** (the same formation): scree and dust have the colour of the rock they come from, soil lies thick in corners and thins out over edges, ledges carry crumbs, and the edge is ragged. Ours ended in a thick lip, beige beside red,
  with bare ledges.
- **Soil lies on the rock's large forms** (`RockPoint::broad`: ledges and corners evened out; `soilOver()`), ever thinner the barer it is, its thickness uneven by a few centimetres. Where there is hardly any rock it lies as before.
- **Rubble has the colour of the rock it broke from** (`fallen()`, `weathered()`): on its way down (`flow()`) it takes that along, so red runs down over grey
  under a red wall. By how much debris there is and how bare it is, or everywhere for a layer that is `ofBeds`. Pale rock leaves pale rubble. From afar
  (`farColours()`) and for loose stones (`fellFrom()`) the same.
- **Grains are laid along the slope**, not thrown on it from above: they were drawn out up to three times on steep soil.
- **Dust and crumbs on ledges** (`dustOn()`, ray_hit.glsl): the scan of the land's first layer, read by the place in space, in the soil's colour there. The higher grains are the last where it thins out. At every distance, by one rule, between two levels.
  It costs less than 0.1 ms.
- **Measured:** detail levels keep their shape as before (99.9 % within 1.4 pixels at the cliff, 2.0 near, the same as without all this); flying over the ledges, 6 sudden changes in 7 s away from the border (19 before).
- **Not good yet:** thin combs where beds are thinner than a texel; the cliff's top edge changes from brown soil to red rock at a line.

## Loose stones, relief of their own (2026-12-23, night)
- **From close they looked like wax** beside sharp ground: the land's file said their own pictures were sharp down to 2 to 3.5 mm, and the rock's scan only took over below that; they are soft up to four texels, 1 to 2 cm.
- **Now measured on loading** (`texelOf()`, renderer_stands.cpp) from the picture's size and the mesh; the file only says what a stone is made of (`"ofRock": true`, was `"grain": 0.0018`).
- **Below that the stone has the rock's skin** (`stoneSkin()`, ray_hit.glsl), the scan at its true size whatever the stone's: its colour, its direction and its heights. The place seen moves with the relief, and light has to pass over it
  (`skinOpen()`, asked by `leaves()`), the sun's in 8 steps and all other light in 4, by the same rule as on the ground. It fades in with the distance and between two levels of the scan.
- **Faces take their picture from a side that sees them** (stone.cpp): ledges had the picture of what hid them, and looked torn.
- **Costs** 0.2 to 0.35 ms of path tracing (RTX 4080, 1440p, DLSS Quality, 110 degrees). Walking up to a stone, the sudden changes left are grass heads passing close by, none on the stones.
- **Not good yet:** outlines are the mesh's (1 cm times the stone's size); river cobbles have only their own picture.

## Speed pass (2026-12-23, late night)
RTX 4080, 1440p, DLSS Quality, 110 degrees, both routes at the game's own speed, ms a frame (walk, run, turn, river):

| | before (6cc1b879) | after (300caf88) |
|---|---|---|
| meadow | 18.4, 18.2, 19.0, 20.0 | 14.6, 15.2, 15.7, 16.5 |
| cliff | 17.7, 16.3, 15.8, 16.5 | 14.4, 13.9, 14.2, 14.4 |

What took the time wasn't what I thought; each was found by turning single parts of a shader off in one run.
- **Which plants stand where was asked anew for every pixel**, of 14 kinds, with some 40 noises: 1.4 ms in the meadow. Now worked out with the tile (`land_growth.comp`, 22 KB a tile, for every 16th texel). Pictures alike.
- **Painted plants**: one way to the sun a pixel, to the soil or to the leaves by what each sends back: 0.55 ms.
- **Leaves' opacity maps are taken as they are** where a cell of them is finer than a pixel (an instance flag): 0.6 to 0.7 ms. By a plant's largest leaf, not its mean one: that gave green sheets. A cell of more than 24 texels had been called leaf unseen, which bounced
  light had met all along.
- **A tile's highest place was looked for by one thread** over 66,000 texels while the GPU waited; now each group brings its own by an atomic maximum: a tile takes 0.41 ms, not 0.57. A pass that writes into the buffer it reads from is several times slower: clear it in the pass before.
- **The clouds' light goes round once a second**, their distance maps too (was twice): 0.6 ms, no difference after 40 s of moving clouds.
- In motion no less calm: 147 sudden changes a second on the meadow run, 172 before.

Tried and dropped: making new land on the compute queue (no gain: the GPU is busy, the work only gets in the way of the rest); the smooth land under a tile looked up for every 64 texels (no gain); finer opacity maps (0.1 ms); no empty records in the
traced scene (0.1 ms, and plants would be missing for a frame).

**Where the meadow's 15.5 ms go now:** tracing 6.4 (first ray 1.5, relief and stones 0.8, painted plants 2.5, sun 1.4), clouds and bounced light 3.3, DLSS 2.4, new land 1.3, traced scene 0.8, the rest 1.3. No part of it waits for nothing any more.
90 fps (11.1 ms) takes something larger: the sun's and the first bounces' rays in a pass of their own that sorts them, or less exact far plants.

## Calm plants (2026-12-23, late night)
The user finds the grass, and perhaps all of the picture, noisier than they like, and values clear, realistic plants. Tuning towards the reference's finest contrast had gone the other way.
- **It is not the path tracer's noise.** Settled pictures of the same ten places of a walk change more from one to the next (1.18 of 255 beyond their own movement) than the moving, denoised ones (0.65): blades are thinner than a pixel, and another one is in
  front each time. No denoiser can take that away; NVIDIA's guide says as much of noisy guides (DLSS-RR Integration Guide, 3.5).
- **A blade thinner than a pixel has the light of its whole tuft** (`findTuft()`, `throughTuft()`, path_tracing.glsl; `land.leaf-pixels`, 1): how its leaves face the sun and what of it gets through to that place, from what was measured of the plant (FarShape), as the painted
  plants have it; what else shades it is asked for from outside the tuft. How wide its blades are is measured on loading (leaf_width.h). `bladeShare`, dropped the day before for the reference's sake, had done some of it with a fixed width and without the shade.
- **The night's sharpening is taken back** (`path-tracing.sharpness` 0, `path-tracing.motion-sharpness` 0.5).
- **Measured** (meadow at eye height, against the evening): contrast between neighbouring pixels 24 to 29 % less, 8 pixels apart 3 to 11 %, light and colour within 3 %; flicker walking 19 % less. 0.2 to 0.35 ms.
- **Tried and dropped:** fewer and wider blades with as much leaf (coarse and patchy, contrast in the distance 28 % up, motion no calmer: 0.89 against 0.76 with the mean light alone); the mean of the leaves' colours (5 % calmer, but redder and less clear); calmer directions for the
  denoiser (nothing); its responsivity mask (2 %, and NVIDIA advises against it); ground 1.5 times coarser (nothing); plants painted from half as far on (3 % in the distance).
- Taller grass must be held against this: twice as large it flickered 43 % more, measured before the mean light.

## Second speed pass (2026-12-24)
The owner: 64 fps is really bad, it must be 90 to 120. RTX 4080, 1440p, DLSS Quality, 110 degrees, both routes at the game's own speed, ms a frame (walk, run, turn, river):

| | after the calm plants | now (51dc2419) |
|---|---|---|
| meadow | 64 fps | 10.2, 10.7, 11.2, 11.7: 92 fps, slowest 1 % 74 |
| cliff (this route has no river: first 6 s, next 5, next 4, the rest) | 71 fps | 10.5, 10.5, 11.3, 11.2: 93 fps, slowest 1 % 77 |

The averages are over runs of 32 s, of which the last 10 (meadow) and 14 (cliff) stand still. Moving only: 91 and 93 fps, slowest 1 % 73 and 77. One run each.

- **The eye's rays are a ray program** (`path_trace.rgen`), gathered by what they have met before it is lit (`reorderThreadNV`). Without the extensions, or with `MERIDIAN_NO_RAY_PROGRAMS` set, the pixel shader `path_trace.frag` does the same work (4.1 against 2.9 ms in one view).
- **A loop that runs once cost up to half of the tracing**: that over samples a pixel. Several samples are a shader of their own now (`MANY_SAMPLES`). The same with a rare case: land whose tile isn't made yet had its plants worked out one by one, and every pixel paid 0.1 to 0.3 ms for code it
  hardly ever ran. It takes the mean of its groups now; sudden changes on a run through new land are as many as before.
- **By the second, not by the frame**: the clouds' light (one round in two seconds; a pass may take up to 256 frames), the light memory's paths (as 30 whole frames a second), new land (`land.budget` is for 60 frames a second). A faster machine no longer does more of the same work.
- **The wind among plants is a table around the eye** (`land_gusts.comp`), this frame's and the last one's: 0.3 ms in the meadow.
- **Smaller ones:** the sky's picture by eighths; 5 samples of haze, not 8 (0.21 and 0.17 of 255 from 64 samples, 0.18 and 0.13 before); a kind of plant that hardly shades anything does so by its mean.
- Checked: stills at three places, flicker and sudden changes in motion, the sky after 40 s against light 8 times a second (0.29 of 255 mean, 3.0 in the worst patch), Vulkan's validation with synchronisation on both tracing paths (only the two known findings inside DLSS).

Tried and dropped: bounces and light memory as ray programs; sorting a second time before the sun's rays (0.7 ms worse); finer or coarser groups (nothing); looking up a plant's share when it is needed and not all at once (0.1 ms worse).

**Where the meadow's 10.9 ms go now:** tracing 3.3, DLSS 2.4, clouds and bounced light 2.3, new land 0.9, traced scene 0.8, the rest 1.2. Turns and the river are still under 90. 120 fps (8.3 ms) needs 2.6 ms more, and DLSS alone is 2.4.

## Risks
- The last centimetres: nobody we found has published them path traced at this fineness.
- Grown land can be right and still dull. Many previews and one pair of eyes are the answer.
- Stage 3 took its authors some 20 minutes for 256 m at 6 cm on a slower card.
- 90 fps is reached on average (2026-12-24), not in every moment; 120 needs about 2.6 ms more. Taller grass and trees will cost some of it again.
- A stream needs water that looks right, which is a later topic. Until then its bed is dry or
  nearly so.
- The pinned benchmark flies over the Napf: a new route is needed, and both run once to compare.

## Left for later
Water, snow, trees, weather's traces (rain, mud), footprints. The description has room for them.

## What the outside research changed
- Kept, as both came to it alone: one description of the land, far as the measured average of near,
  rock bodies for overhangs, real and made land judged without labels, speed first.
- Ground triangles are kept, not remade each frame. NVIDIA's own sample spends some 2.4 ms a frame on
  remaking, in a heavier scene on a newer card.
- Real land before grown land.
- Grass has a plan by distance; the first draft only put it off.
- Averages depend on the direction of eye and sun.
- Not taken over: rings of 1.6 million triangles as settled; 4 to 6 pixels between points may show
  at one's feet, so the finer ones are tested too.
- The reports didn't have Oasis or the overhangs paper; they stay for stages 2 and 3.
- Licences: the glacier erosion code by Inria is not for commercial use, RichDEM and Hesiod are GPL.
  Read, don't copy.

Reports: `~/Projects/dev/meridian-research/astra/land/report.md` and `ground/report.md`.
