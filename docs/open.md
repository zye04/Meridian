# What is known to be missing or wrong

Not ranked yet: the ranking comes from the picture test (the same views and flights at several hours, next to photographs),
which is the next piece of work. Remove a line in the commit that mends it.

## In the picture

- **The distance is bland** (the owner, 24 December, on the view 1500 1190 -600 at 14:00: "absolutely bland and worse"). Distant land spans 2.7 stops from dark to
  bright, photographs of the same mountains 4.3 to 6.3; the light itself has only 2.4 there, so it is the land and not the eye, which only stopped hiding it (3.5 with the
  camera's added contrast). Clouds now stand over it and the green goes as
  far as it really does, which didn't change that number: missing are dark woods of broad leaves above
  all, then meadow that changes from lush to dry (decisions.md, "Mountain air, and why the distance is dull"). At 17:00, with the sun from the side, 3.8. `trials/eye/distance.py`.
- **At dusk land seems too light** beside the sky since the eye (view 1500 1190 -600, 19:36). Dullness itself: waiting for the owner's own monitor.
- **Open ground is as smooth as felt**, and that is most of what says "not real" from afar (the owner, 24 December: "this doesn't look photorealistic AT ALL"). Seen from above, an
  open alpine meadow changes by 0.11 to 0.14 stops over 2 to 32 m, ours in the same place by 0.03: three to four times too even, and from one 32 m to the next 0.13 against 0.27. Where our
  trees stand it already matches (0.26 against 0.17 to 0.23). Missing: bushes,
  lush hollows and dry streaks, bare patches, changing kinds of plants. `trials/distance/carpet2.py`, `meadow.py`.
- Beyond the 8 km of the map there is no land. In clear mountain air its end shows as a hard blue line, like a sea: ranges behind ranges are missing.
- The forest is a first stage: one spruce for all, blades for needles when one stands right before it, no aspens (a grove of some 60 belongs in front of spot A), no wind, and it ends
  along straight lines where the survey does (`designs/forest.md`).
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
