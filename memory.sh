#!/usr/bin/env bash
# memory.sh FEED — does the DRAM fall asleep on a quiet machine, and what does it cost? (docs/memory.md)
# CPU 1 feeds, CPU 2 handles, CPU HELPER keeps the memory awake. Needs setup.sh and a build. About 25 minutes.

set -euo pipefail
cd "$(dirname "$0")"

FEED=${1:?recording, see src/replay/README.md}
HELPER=${HELPER:-3} SECONDS_=${SECONDS_:-90} BLOCKS=${BLOCKS:-2}
OUT=results/memory-$(date +%Y%m%d-%H%M%S)
mkdir -p "$OUT"

# awake NAME COMMAND... — run the command while another core reads the memory every 500 us
awake() {
  local log=$1 pid; shift
  build/dram keep-awake --cpu "$HELPER" --period-us 500 ${KIND:-} --out "$log" > "$log.json" &
  pid=$!
  sleep 1
  "$@" || { kill "$pid"; return 1; }
  kill "$pid" && wait "$pid"
}
replay() { # NAME SCOPE [options]
  local name=$1 scope=$2; shift 2
  build/replay --recording "$FEED" --scope "$scope" --seconds "$SECONDS_" --producer 1 --consumer 2 "$@" \
    --out "$OUT/$name.csv" > "$OUT/$name.json"
}

build/dram probe --cpu 2 --out "$OUT/probe-empty.csv"
awake "$OUT/probe-helper.log" build/dram probe --cpu 2 --out "$OUT/probe-helper.csv"
KIND=--placebo awake "$OUT/probe-placebo.log" build/dram probe --cpu 2 --out "$OUT/probe-placebo.csv"

for b in $(seq "$BLOCKS"); do
  for scope in one all; do
    replay "$scope-spin-$b" $scope
    awake "$OUT/$scope-helper-$b.log" replay "$scope-helper-$b" $scope
    replay "$scope-self-$b" $scope --wake-dram-us 500
  done
  replay "one-fresh-$b" one --fresh
  awake "$OUT/one-fresh+helper-$b.log" replay "one-fresh+helper-$b" one --fresh
done
python3 memory.py "$OUT"
