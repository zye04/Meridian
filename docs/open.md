# What is known to be missing or wrong

Not ranked yet: the ranking comes from the picture test (the same views and flights at several hours, next to photographs),
which is the next piece of work. Remove a line in the commit that mends it.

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
- The forest grows by its own rule (`designs/forest-rule.md`), but aspens have their places and no model yet, and there is no wind in the trees. Closed woods are a third to a half too rare. Avalanche tracks
  carry trees (left out for now, the owner's word).
- **The grass is too fine to be drawn** (the owner, 25 December: "quite noisy"): blades of some 2 mm, pixels of 3 mm at one's feet and 8 mm at 5 m. Other plants are chosen, with blades of 3.6 mm; the engine must also make any grass simpler with distance.
- **Trees cost 1.6 ms in the densest wood**, 1.3 are allowed: 88 fps, slowest 1 % 74.
- **The ground doesn't know of the trees** (the owner, 25 December: "not as detailed as i would want", "noisy"): under spruces lie the same moss and tufts as in the open. Missing: needles, twigs, cones and
  fallen wood, less grass in the shade.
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
