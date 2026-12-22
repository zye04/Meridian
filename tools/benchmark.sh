#!/usr/bin/env bash
# The speed every change is judged by: a minute's flight while the weather turns, path
# traced, at the two settings that count: native (DLAA) and DLSS Quality. Lower render
# sizes aren't measured: they'd buy speed with the picture.
#
# usage: tools/benchmark.sh [native] [quality] (both by default); the frames go to
# benchmarks/MODE.csv in the cache folder ($XDG_CACHE_HOME/meridian)
set -euo pipefail
cd "$(dirname "$0")/.."
out=${XDG_CACHE_HOME:-$HOME/.cache}/meridian/benchmarks
route=tools/routes/weather.route
mkdir -p "$out"
[[ $# -gt 0 ]] || set -- native quality
for mode in "$@"; do
  case $mode in
    native) dlss=dlaa ;;
    quality) dlss=quality ;;
    *) echo "benchmark.sh: native or quality, not $mode" >&2; exit 1 ;;
  esac
  # One sun for all of them, or the hour would decide.
  ./play.sh --path-tracing on --dlss-mode "$dlss" --weather fair --weather-front 20 \
    --sun 0.198 0.643 -0.740 \
    --benchmark 60 "$out/$mode.csv" --route "$route" > "$out/$mode.log" 2>&1 ||
    { tail -n 3 "$out/$mode.log" >&2; exit 1; }
  echo "== $mode, $(git log -1 --format=%h)"
  python3 -I tools/frame-pacing.py "$out/$mode.csv" "$route"
done
