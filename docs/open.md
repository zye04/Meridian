# What is known to be missing or wrong

Not ranked. A test of the same views and flights at several hours next to photographs, which would rank it, has not been done. Remove a line in
the commit that mends it.

## In the picture

- **The distance is bland** (the owner, 24 December, on the view 1500 1190 -600 at 14:00: "absolutely bland and worse"). Distant land spans 2.7 stops from dark to
  bright, photographs of the same mountains 4.3 to 6.3; the light itself has only 2.4 there, so it is the land and not the eye, which only stopped hiding it (3.5 with the
  camera's added contrast). Clouds now stand over it and the green goes as
  far as it really does, which didn't change that number: missing are dark woods of broad leaves above
  all, then meadow that changes from lush to dry (decisions.md, "Mountain air, and why the distance is dull"). At 17:00, with the sun from the side, 3.8. `trials/eye/distance.py`.
- **At dusk land seems too light** beside the sky since the eye (view 1500 1190 -600, 19:36). Part of it was sunlight from under the horizon, red on grass and trees long after sunset: ended on 25 December (`sunlightAt()`); look again. Dullness itself: waiting for the owner's own monitor.
- **Open ground:** no longer felt (`designs/plant-cover.md`), but at 2 m still a third too even, and too little red against green: bushes and herbs with their own models, and flowers, are missing.
- **Dead level ground has pale dashes all over and streams like drawn with a ruler**, worst on the lake beds of a second place (Many Glacier, tried on 24 December).
- **Maroon Lake is a meadow** (dead level at 965 m, x 2344 to 2526, z -1284): it has no water, its stream runs round it in straight lines, and patches of its bed show as pale dashes. For the water session.
- Beyond the 8 km of the map there is no land. In clear mountain air its end shows as a hard blue line, like a sea: ranges behind ranges are missing.
- The forest grows by its own rule (`designs/forest-rule.md`), but aspens have their places and no model yet. Trees further than 80 m stand still in the wind (`designs/forest-alive.md`). Closed woods are a third to a half too rare. Avalanche tracks
  carry trees (left out for now, the owner's word).
- **Fine things flicker** while one moves: not noise but what is thinner than two pixels (`meridian-research/research_notes/fine_detail_calm_and_crisp.md`). Less since what moves is softened (decisions, "Calm while moving"):
  still 3.5 % of the pixels walking in the meadow, 5.4 % in the forest. Most of what is left is light from needle to needle and trees against the sky.
- Under an overcast sky the exposure rises and the sky goes nearly white, its structure lost (since cloud shadows are at full strength).
- Forest floor in the sun: its smallest shadows are 1.17 times as light as the exact tracer's; cause unknown. In the meadow 1.02 to 1.05.
- Meadows have two grasses and seed heads now; herbs with broad leaves and flowers are missing. The soil between the tufts is dark since 25 December; the meadow from above has not been held against the satellite since.
- In evening shade grass beyond some 25 m is 14 to 19 % too light (decisions, "Another grass").
- **Trees cost 1.6 ms in the densest wood**, 1.3 are allowed. On foot there 78 to 86 fps (25 December, 90 degrees, a card shared with other work), slowest 1 % 62 to 71; 90 are wanted. The shrubs and small tufts cost 0.36 ms of it.
- **Wind in the trees was judged by single pictures and numbers only**: no film of it was looked at, nor held beside one of real trees (`designs/forest-alive.md`, marks).
- **The strict build and `tools/scene-check.sh` have not been run** since 24 December; much of the ground, the plants and the trees has changed since on purpose.
- **The second after a stop** has not been filmed since what moves is softened (decisions, "Calm while moving").
- The trial spruces are as bright as they should be (measured again 24 December: a stand covering 80 % and more sends back 0.40 to 0.48 of a meadow's light, by satellite 0.34
  to 0.53, and the exact tracer agrees with the played one within 3 %). The 0.12 noted before was a mistake: it had picked the shadows between the trees.
- At `--fov 50` all grass was gone in one view (2636.5 1041.2 -1866.5, pitch 0.10).
- No water: streams are dry beds.
- No rain, snow or wet ground.
- A dark brown band runs along the foot of the hill in the first view, as even as if drawn with a ruler.
- Far plants are painted on the land; from the air the meadow looks flatter than it is.
- Emissive surfaces give no light.

## In the engine

- Without NVIDIA's denoiser the picture stays noisy: other cards need one of their own.
- Older clouds made of noise are still in the code beside the grown ones, for a start without `assets/clouds`.
- New land costs what it costs: no limit a frame, so the slowest 1 % of frames are at 68 to 85 fps.
- What was pushed is forgotten when the program ends: no saves.
- Frames aren't paced to the screen, and input isn't timed against them.
- DLSS isn't told of exposure changes, so its history is not rescaled while the exposure adapts.
- No HDR output.
- Assets cooked by an older cook aren't cooked again by themselves.
