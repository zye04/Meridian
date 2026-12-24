# What is known to be missing or wrong

Not ranked yet: the ranking comes from the picture test (the same views and flights at several hours, next to photographs),
which is the next piece of work. Remove a line in the commit that mends it.

## In the picture

- **The distance is bland** (the owner, 24 December, on the view 1500 1190 -600 at 14:00: "absolutely bland and worse"). Distant land spans 2.7 stops from dark to
  bright, photographs of the same mountains 4.3 to 6.3; the light itself has only 2.4 there, so it is the land and not the eye, which only stopped hiding it (3.5 with the
  camera's added contrast). Missing: dark forest; structure on slopes of rubble; shadows of clouds (with scattered clouds hardly one stands over the valley, and none
  falls on it: chance or fault, not known yet). At 17:00, with the sun from the side, 3.8. `trials/eye/distance.py`.
- **At dusk land seems too light** beside the sky since the eye (view 1500 1190 -600, 19:36). Dullness itself: waiting for the owner's own monitor.
- Beyond the 8 km of the map there is no land, only haze.
- There are no trees. The real slope at spot A is about half green, most of it forest.
- The trial spruces themselves send back about a third of what real spruce forest does (a closed stand against a meadow 0.12, by satellite 0.34 to 0.53;
  few squares, so roughly): find the cause in the tree or in its light before they go in, not in the camera.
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
