# What is known to be missing or wrong

Not ranked yet: the ranking comes from the picture test (the same views and flights at several hours, next to photographs),
which is the next piece of work. Remove a line in the commit that mends it.

## In the picture

- **Everything looks duller than it should** (the owner, 24 December), not only plants. Measured at 2636.5 1041.2 -1866.5, 15:00: the
  land spans 3.3 stops from dark to bright (2 to 98 %), four photographs of such land 5.7 to 8.3. The light before the camera has 3.1:
  the scene has no dark things, and our camera adds no contrast as real ones do. The local exposure and the shade's lift aren't it.
- Beyond the 8 km of the map there is no land, only haze.
- There are no trees.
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
