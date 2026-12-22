# Clouds grown from physics

Offline tools (CUDA). `docs/history/designs/2026-12-22-sky-from-physics.md` has
the why and the measurements.

    nvcc -O3 -std=c++20 -use_fast_math -Xcompiler "-O3 -fopenmp" simulate.cu -lcufft -lgomp -o simulate
    nvcc -O3 -std=c++20 -use_fast_math -Xcompiler "-O3 -fopenmp" reference.cu -lgomp -o reference

`simulate CASE N K DX DZ SECONDS OUT [RESTART]` grows the clouds of one kind of
air: `bomex` (trade cumulus), `arm` (cumulus over land), `dycoms`
(stratocumulus), `alto` (altocumulus; `MOIST` g/kg), `storm` (thunderstorms; `NB` sets how many). N is a power of
two, K a multiple of 20 to 50. For `arm`: `FLUX` times the ground's heat and vapour,
`MOIST` g/kg more in the clouds' air, a lid of `LIDK` K at `LID` m; for `dycoms`: the
layer's top `LID`, its water `MOIST` and that of the air `ABOVE` (g/kg). RESTART continues a run, on a finer grid too:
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

The other skies, each about ten minutes long:

    # Stratocumulus: a layer kept turning over by its top's cooling.
    ./simulate dycoms 256 60 25 20 7200 sc25.bin
    ./simulate dycoms 512 96 12.5 12.5 1500 sc12.bin sc25.bin
    PS=101780 ND=1.5e8 GLOW=70 GLOWBELOW=22 SINKING=3.75e-6 WARMTH=.01223 VAPOUR=3.77e-5 \
        START=300 STATE=0 RIM=0 ./refine sc12.bin sky 1024 192 6.25 6.25 0 3200 3200 900.5 5

    # Fewer cumulus, small ones (20 % cover; the land sky above has 30 %): drier air
    # under a lower lid, less heat from the ground. From the ground up, unfed.
    export FLUX=.6 MOIST=-2.2 LID=1700 LIDK=2   # and a50, a25, a12 as above
    WARMTH=.072 VAPOUR=.96e-4 START=240 STATE=0 RIM=0 \
        ./refine a12.bin sky 1024 304 6.25 6.25 0 3200 3200 840.5 5

    # More, broken cumulus: moister air under a lid. Else as the land sky, 840 s long.
    export FLUX=1 MOIST=2 LID=2500 LIDK=3

    # Overcast: a deeper layer under moister air, which leaves no gaps.
    export LID=1250 MOIST=8.2 ABOVE=5
    ./simulate dycoms 256 80 25 20 7200 s25.bin
    ./simulate dycoms 512 128 12.5 12.5 1500 s12.bin s25.bin
    PS=101780 ND=1.5e8 GLOW=70 GLOWBELOW=22 SINKING=3.75e-6 WARMTH=.01223 VAPOUR=3.77e-5 \
        START=300 STATE=0 RIM=0 ./refine s12.bin sky 1024 256 6.25 6.25 0 3200 3200 900.5 5

    # Altocumulus, 12.8 km wide: simulate only lays out the air (it would freeze part).
    export ROOT=3750 PS=101000 ND=1e8 GLOW=60 GLOWBELOW=15 RIM=0
    MOIST=5.0 ./simulate alto 512 240 25 25 5 a0.bin
    ./refine a0.bin a1.bin 512 128 25 25 2800 6400 6400 2700
    Z0IN=2800 START=300 STATE=0 ./refine a1.bin sky 1024 96 12.5 12.5 3500 6400 6400 900.5 5

    # The same in patches with blue between them: before the second line,
    python3 patches.py a0.bin 3600 4300 7e-4 .5 4000

    # Cirrus (tufts; streaks: all one way, like motion blur from below) and cirrocumulus (cells;
    # START=1500, 2100.5 s; streaky too, not in the game's skies now), 12.8 km wide, of ice:
    nvcc -DICE ... refine.cu -lcufft -lgomp -o refine-ice
    python3 cirrus.py ci.bin tufts 4 50
    PS=100000 RIM=0 ROOT=8000 STATE=0 START=900 \
        ./refine-ice ci.bin sky 1024 208 12.5 12.5 7200 6400 6400 1500.5 10
    # At 25 m (cirrus.py without the 4 50; 1024 128 25 25 6600 12800 12800) they are soft.

    # Thunderstorms, 38.4 km wide at 75 m, for a sky seen from afar:
    NB=1 DAMP=.5 ./simulate storm 256 144 150 125 1500 st150.bin
    DAMP=.5 START=600 EVERY=10 ./simulate storm 512 240 75 75 1200.5 sky st150.bin

The game names its skies and their cover in `presets/skies.json`; `cover.py FOLDER...`
measures a series' cover (the share of columns over an optical depth of 1).
