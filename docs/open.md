# What is known to be missing or wrong

Not ranked yet: the ranking comes from the picture test (the same views and flights at several hours, next to photographs),
which is the next piece of work. Remove a line in the commit that mends it.

## In the picture

- **Still duller than it should be** (the owner, 24 December), though less since `Grade::depth`: under a dull sky the land spans 2.8
  stops, photographs 5.4 to 7.7.
- Beyond the 8 km of the map there is no land, only haze.
- There are no trees. The real slope at spot A is about half green, most of it forest.
- Spruces are too dark since `Grade::depth` (lightness 7 to 10, in photographs 12 to 30), sunlit land lighter than in photographs: the camera, next.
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
