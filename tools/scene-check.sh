#!/usr/bin/env bash
# Is the traced scene the same as before, to the last bit? For changes that should only move code.
#   tools/scene-check.sh save DIR [BUILD]     write the scene of every view below into DIR
#   tools/scene-check.sh compare DIR DIR2     exit code 1 and the first differences if they are not alike
# It looks at what the rays can meet (renderer_records.cpp) and at the first surface's depth, normal and
# colour, not at the finished picture: a path traced one never repeats exactly.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
case ${1:-} in
save)
  out=$(realpath -m "$2")
  build=${3:-build-release}
  mkdir -p "$out"
  # The meadow, from above, the foot of the cliff, a ledge seen from above, the river's stones, the far valley.
  cat > "$out/views.txt" <<V
warm --camera 298.567 1122.236 299.6 2.07 -0.12 --frames 30
meadow --camera 298.567 1122.236 299.6 2.07 -0.12 --frames 30
above --camera 298.567 1122.236 299.6 2.07 -0.9 --frames 30
cliff --camera 163.444 1126.832 184.556 -0.628 0.153 --frames 30
wall --camera -1388.3 1804.6 -25.5 -1.366 0.543 --frames 30
valley --camera 450 1147.3 -260 1.8 0.12 --frames 30
V
  cd "$root"
  flock /tmp/meridian-gpu.lock timeout 170 "$build/game/game" \
    --terrain "${LAND:-assets/terrain/maroon-bells-2.height}" --placement off --path-tracing on --dlss-mode quality \
    --fov 110 --weather fair --skies presets/skies.json --sun 0.87 0.47 -0.12 \
    --set land.things=0 --set land.memory=5000 --set land.coarser=3 --set land.wait=on --set land.check=on ${EXTRA:-} \
    --capture-records --capture-surfaces --capture-views "$out/views.txt" "$out" > "$out/log.txt" 2>&1 || { tail -5 "$out/log.txt"; exit 1; }
  for view in meadow above cliff wall valley; do
    echo "== $view"; head -5 "$out/$view-records.txt"
  done
  ;;
compare)
  bad=0
  for view in meadow above cliff wall valley; do
    if cmp -s "$2/$view-records.txt" "$3/$view-records.txt"; then
      echo "$view: the same scene ($(tail -n +6 "$2/$view-records.txt" | wc -l) records)"
    else
      bad=1
      echo "$view: DIFFERENT"
      diff <(head -5 "$2/$view-records.txt") <(head -5 "$3/$view-records.txt") || true
      diff <(tail -n +6 "$2/$view-records.txt") <(tail -n +6 "$3/$view-records.txt") | grep '^[<>]' | head -6 || true
    fi
    for part in depth normal diffuse; do
      cmp -s "$2/$view-$part.pfm" "$3/$view-$part.pfm" || echo "  $view: first surface's $part differs"
    done
  done
  exit $bad
  ;;
*)
  sed -n 2,7p "$0"
  exit 2
  ;;
esac
