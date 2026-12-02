#!/usr/bin/env bash
# One GPU, several lanes: every game run goes through here so the shared log
# shows who held the GPU, for how long, and how long they waited.
#   tools/gpu-run.sh LANE SECONDS -- ./build-release/game/game ...
# SECONDS is the run's budget: the run is stopped at that wall time.
set -u
if [ $# -lt 4 ] || [ "$3" != "--" ]; then
  echo "usage: $0 LANE SECONDS -- command..." >&2
  exit 2
fi
lane=$1
budget=$2
shift 3
log=${MERIDIAN_GPU_LOG:-/home/zye/Projects/dev/meridian/.superpowers/gpu-log.tsv}
mkdir -p "$(dirname "$log")"
queued=$(date +%s)
exec 9>/tmp/meridian-gpu.lock
flock 9
start=$(date +%s)
timeout --signal=INT --kill-after=10 "$budget" "$@"
status=$?
end=$(date +%s)
flock -u 9
printf '%s\t%s\twait %ds\theld %ds of %ds\texit %d\t%s\n' "$(date -d "@$start" +%H:%M:%S)" \
  "$lane" "$((start - queued))" "$((end - start))" "$budget" "$status" "$(pwd | sed 's|.*/||')" >>"$log"
exit $status
