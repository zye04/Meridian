# Clouds grown from physics

Offline tools (CUDA). `docs/history/designs/2026-12-22-sky-from-physics.md` has
the why and the measurements.

    nvcc -O3 -std=c++20 -use_fast_math -Xcompiler "-O3 -fopenmp" simulate.cu -lcufft -lgomp -o simulate
    nvcc -O3 -std=c++20 -use_fast_math -Xcompiler "-O3 -fopenmp" reference.cu -lgomp -o reference

`simulate CASE N K DX DZ SECONDS OUT [RESTART]` grows the clouds of one kind of
air: `bomex` (trade cumulus), `arm` (cumulus over land), `dycoms`
(stratocumulus), `storm` (thunderstorms; `NB` sets how many). N is a power of
two, K a multiple of 20 to 50. RESTART continues a run, on a finer grid too:
grow coarse, then refine. OUT holds N, K, dx, dz, the extinction (1/m), then
the state.

`reference IN OUT.ppm WIDTH SECONDS YAW PITCH SUN_AZIMUTH SUN_ELEVATION HEIGHT X
FOV` path traces it (angles in radians, FOV in degrees; environment `X=1` for
simulate's files, `CY` the camera's y). `aim.py FILE DISTANCE AZIMUTH` prints
X, CY and YAW that look at the tallest cloud.

Tried (RTX 4080): `bomex 256 150 25 20 5400` 55 s, `arm 256 128 50 40 7200`
36 s, `dycoms 256 120 25 12.5 4500` 44 s, `NB=1 storm 256 160 150 125 2400`
50 s.

`refine` grows clouds of simulate's on, much finer, for a few minutes: one
cloud alone in a small box, or (`RIM=0`, a box as wide as the file's) the whole
sky. It is warm air only, no ice or rain. Its droplets thin out where dry air
mixes in, so edges fray; simulate's don't.

    nvcc -O3 -std=c++20 -use_fast_math -Xcompiler "-O3 -fopenmp" refine.cu -lcufft -lgomp -o refine
    ./refine IN OUT N K DX DZ Z0 X Y SECONDS [EVERY]

With EVERY it writes a series for the engine, `OUT.0000.clouds` and on, each
moment with the wind that carries it to the next (`pack.h` has the format).
`START` seconds pass before the first: the fine eddies need about four minutes.
`pack IN OUT.clouds [FLOOR]` packs one of the raw files instead:

    g++ -O3 -march=native -std=c++20 -fopenmp pack.cpp -o pack

The engine takes either: `--cloud-volume FILE.clouds` or `--cloud-volume FOLDER`.

`assets/` isn't in git. The land sky, 6.4 km at 6.25 m, takes about 13 minutes
and 14.8 GB of GPU memory (close what else uses it). The fine box starts above
the ground, so a coarse run feeds it the air that rises from below:

    ./simulate arm 128 128 50 40 14400 a50.bin
    ./simulate arm 256 256 25 20 1500 a25.bin a50.bin
    ./simulate arm 512 400 12.5 12.8 480 a12.bin a25.bin
    WARMTH=.12 VAPOUR=1.6e-4 SLICES=below.bin FLOOR=812.5 STATE=0 RIM=0 \
        ./refine a12.bin coarse 512 208 12.5 12.5 0 3200 3200 610
    START=240 STATE=0 RIM=0 BELOW=below.bin \
        ./refine a12.bin sky 1024 304 6.25 6.25 812.5 3200 3200 360.5 5
