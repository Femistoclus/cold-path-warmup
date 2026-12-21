#!/usr/bin/env bash
# parts.sh FEED — which part of the core's state makes the first call after a pause slow? (docs/first-call.md)
# Two cycles of eight rotations, then four runs with counters. CPU 1 feeds, CPU 2 handles, CPU HELPER keeps the memory
# awake. Needs setup.sh and a build. About 30 minutes.

set -euo pipefail
cd "$(dirname "$0")"

FEED=${1:?recording, see src/replay/README.md}
HELPER=${HELPER:-3}
OUT=results/parts-$(date +%Y%m%d-%H%M%S)
mkdir -p "$OUT"

build/replay-parts --recording "$FEED" --trace "$OUT/code.txt" > "$OUT/trace.json"
build/dram keep-awake --cpu "$HELPER" --period-us 500 > /dev/null &
trap 'kill %1' EXIT

run() { # NAME ROTATION [options]
  local name=$1 rotation=$2; shift 2
  build/replay-parts --recording "$FEED" --code "$OUT/code.txt" --rotation "$rotation" --producer 1 --consumer 2 "$@" \
    --out "$OUT/$name.csv" | tee "$OUT/$name.json"
}
for cycle in 1 2; do
  for rotation in 0 1 2 3 4 5 6 7; do run "time-$cycle-$rotation" "$rotation"; done
done
rotation=0
for group in bdx-data bdx-fetch bdx-tlb bdx-direction; do
  run "count-$group" $rotation --group $group
  rotation=$((rotation + 2))
done
python3 parts.py "$OUT"
