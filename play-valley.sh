#!/usr/bin/env bash
# The valley, path traced: content/places/maroon-bells.json. F walks or flies, F2 opens the settings,
# Esc leaves. More flags are passed on: ./play-valley.sh --dlss-mode balanced --hour 19
set -euo pipefail
cd "$(dirname "$0")"
exec flock /tmp/meridian-gpu.lock ./build-release/game/game \
  --place maroon-bells \
  --dlss-mode quality \
  --fov 110 \
  --hour 15.5 \
  --day-length 48 \
  --weather fair \
  --skies presets/skies.json \
  "$@"
