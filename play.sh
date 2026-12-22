#!/usr/bin/env bash
# Launches the game the way it is currently played; with --editor, the editor
# around the same game. Edit freely: one flag per
# line; docs/reference/cli.md says what each does. Extra arguments are passed
# on, e.g. ./play.sh --camera -292.4 1232.8 401.6 2.356 0.2 (inside the forest).
set -euo pipefail
cd "$(dirname "$0")"

effects=(
  cloud-shadow=0.6
  cloud-footprint=1
  shade-light=1
  cloud-cells=2
  cloud-cirrus=1
  cloud-cirrus-veil=1
  far-matte=1
  ground-canopy=1
  voxel-brick-hiz=1   # 2026-12-03: faster in forest views, same picture
  cloud-sun-march=1   # 2026-12-03: removes the contour lines in clouds toward the sun
  exposure-shade=1    # 2026-12-03: brighter forest interior; 0 = as before, try 1.5 or 2
)

program=game
for argument in "$@"; do
  if [[ $argument == --editor ]]; then
    program=meridian-editor
  fi
done

exec flock /tmp/meridian-gpu.lock "./build-release/game/$program" \
  --terrain assets/terrain/relief-0.5.height \
  --trees \
  --visibility on \
  --look clearings \
  --shadow-scroll on \
  --gi-fresh-budget 1024 \
  --camera -801.5 1079.7 -107.5 2.356 0.02 \
  --fov 110 \
  --hour 15.5 \
  --day-length 48 \
  --voxel-self-shadow 0 \
  --voxel-fine 500 \
  --cascade-ladder on \
  --grass-trunk on \
  --grass-banks on \
  --foliage-specular-aa neighbours \
  --forest-patches on \
  --tree-palette energy2c \
  --weather scattered \
  --skies presets/skies.json \
  --effects "$(IFS=,; echo "${effects[*]}")" \
  "$@"
