#!/usr/bin/env bash
# The game, as it is played: the valley, path traced. F walks or flies, E pushes, F2 opens the settings, Esc leaves.
# More flags are passed on: ./play.sh --dlss-mode balanced --hour 19. With --editor, the editor around the same game.
# docs/reference/cli.md says what each flag does.
set -euo pipefail
cd "$(dirname "$0")"

program=game
for argument in "$@"; do
  if [[ $argument == --editor ]]; then
    program=meridian-editor
  fi
done

exec flock /tmp/meridian-gpu.lock "./build-release/game/$program" \
  --dlss-mode quality \
  --fov 110 \
  --hour 15.5 \
  --day-length 48 \
  "$@"
