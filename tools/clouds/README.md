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

`pack.py IN OUT.clouds` packs simulate's file for the engine (`--cloud-volume
OUT.clouds`): 105 M cells become about 12 MB. `assets/` isn't in git; to grow
`assets/clouds/land-cumulus.clouds` again (about 5 minutes, 10 GB of GPU
memory):

    ./simulate arm 128 128 50 40 14400 a50.bin
    ./simulate arm 256 256 25 20 1500 a25.bin a50.bin
    ./simulate arm 512 400 12.5 12.8 480 a12.bin a25.bin
    python3 pack.py a12.bin ../../assets/clouds/land-cumulus.clouds
