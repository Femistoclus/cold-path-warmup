#!/usr/bin/env bash
set -eu
export LC_ALL=C

usage() {
  cat <<'EOF'
Usage: pmu-stat.sh --output DIR [--event NAME]... [--group '{NAME,NAME}']
                   [--interval-ms MS | --region] -- COMMAND [ARG...]

Count user-space events for the launched thread from exec to exit. The new
output directory receives perf's raw output, logs, and a measurement manifest.
Default group: {cycles,instructions,branches,branch-misses}.
Use named perf events or explicit core PMU aliases such as cpu_core/cycles/.
Interval mode requires at least 100 ms. Aggregate mode is the default.
Use --region only with the structure-demo binary to count its measured batch.
EOF
}

die() {
  printf '%s\n' "pmu-stat: $*" >&2
  exit 2
}

add_event() {
  local event=$1
  local symbol='[[:alpha:]_][[:alnum:]_.-]*'
  local core_pmu='(cpu|cpu_core|cpu_atom|armv[0-9]+_pmuv[0-9]+(_[0-9]+)?|apple_[[:alnum:]_]+_pmu)'
  if ! [[ $event =~ ^($symbol(:u)?|$core_pmu/$symbol/u?)$ ]]; then
    die "expected one named CPU event, got '$event'"
  fi
  local alias=${event%:u}
  alias=${alias%/u}
  alias=${alias%/}
  if [[ ${alias##*/} =~ ^r[[:xdigit:]]+$ ]]; then
    die "raw event encodings are unsupported: '$event'"
  fi
  local previous
  for previous in ${requested+"${requested[@]}"}; do
    [[ $alias != "$previous" ]] || die "duplicate event '$alias'"
  done
  requested+=("$alias")
}

output=
interval_ms=0
region=0
requested=()
perf_events=()
while (($#)); do
  case "$1" in
    --help|-h)
      usage
      exit 0
      ;;
    --output)
      (($# >= 2)) && [[ -n $2 ]] || die 'missing --output value'
      output=$2
      shift 2
      ;;
    --event)
      (($# >= 2)) || die 'missing --event value'
      add_event "$2"
      perf_events+=(-e "$2")
      shift 2
      ;;
    --group)
      (($# >= 2)) || die 'missing --group value'
      if ! [[ $2 =~ ^\{[^,]+(,[^,]+)+\}$ ]]; then
        die "expected a comma-separated group in braces, got '$2'"
      fi
      group=${2#\{}
      group=${group%\}}
      IFS=, read -r -a members <<< "$group"
      for event in "${members[@]}"; do
        add_event "$event"
      done
      perf_events+=(-e "$2")
      shift 2
      ;;
    --interval-ms)
      (($# >= 2)) || die 'missing --interval-ms value'
      [[ $2 =~ ^[1-9][0-9]{2,8}$ ]] || die 'interval must be an integer from 100 to 999999999 ms'
      interval_ms=$2
      shift 2
      ;;
    --region)
      region=1
      shift
      ;;
    --)
      shift
      break
      ;;
    *) die "unknown option '$1'; see --help" ;;
  esac
done

[[ -n $output ]] || die '--output is required'
(($#)) || die 'command is required after --'
((!region || !interval_ms)) || die '--region and --interval-ms are mutually exclusive'
[[ $(uname -s) == Linux ]] || die 'Linux and a working perf installation are required'
command -v perf >/dev/null || die 'perf is unavailable in PATH'

if [[ ${#requested[@]} == 0 ]]; then
  requested=(cycles instructions branches branch-misses)
  perf_events=(-e '{cycles,instructions,branches,branch-misses}')
fi

mkdir -- "$output" || die 'use a new output directory under an existing parent'
script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
printf '%s\n' "${requested[@]}" > "$output/events.txt"
perf_args=(stat --no-inherit --all-user --no-big-num -x ';' -o "$output/perf.stat" "${perf_events[@]}")
if ((interval_ms)); then
  perf_args+=(--interval-print "$interval_ms")
fi
control_dir=
scope=whole-process
if ((region)); then
  scope=measured-batch
  control_dir=$(mktemp -d /tmp/coldpath-pmu.XXXXXXXX) || die 'cannot create a private control directory'
  trap 'rm -f -- "$control_dir/control" "$control_dir/ack" "$control_dir/complete"; rmdir -- "$control_dir"' EXIT
  trap 'exit 129' HUP
  trap 'exit 130' INT
  trap 'exit 143' TERM
  mkfifo -m 600 -- "$control_dir/control" "$control_dir/ack" || die 'cannot create perf control FIFOs'
  perf_args+=(--delay=-1 "--control=fifo:$control_dir/control,$control_dir/ack")
fi

{
  printf 'scope=%s\ncounted_tasks=initial-thread\nprivilege=user\ninterval_ms=%s\n' "$scope" "$interval_ms"
  printf 'kernel=%s\n' "$(uname -srmo)"
  printf 'perf_version=%s\n' "$(PERF_CONFIG=/dev/null perf --version 2>/dev/null || printf unknown)"
  printf 'cwd=%q\n' "$PWD"
  if [[ -r /proc/self/status ]]; then
    awk '/^Cpus_allowed_list:/ { print "allowed_cpus=" $2 }' /proc/self/status
  fi
  printf 'cpu_model:\n'
  if [[ -r /proc/cpuinfo ]]; then
    awk -F: '/^(vendor_id|cpu family|model[[:space:]]|model name|stepping|microcode|CPU implementer|CPU architecture|CPU variant|CPU part|CPU revision)[[:space:]]*:/ && !seen[$0]++ { print "  " $0 }' /proc/cpuinfo
  fi
  printf 'perf_command=PERF_CONFIG=/dev/null COLDPATH_PMU_REGION_DIR=%q ' "$control_dir"
  printf '%q ' perf "${perf_args[@]}" -- "$@"
  printf '\n'
} > "$output/manifest.txt"

perf_status=0
PERF_CONFIG=/dev/null COLDPATH_PMU_REGION_DIR="$control_dir" \
  perf "${perf_args[@]}" -- "$@" > "$output/workload.stdout" 2> "$output/stderr.log" || perf_status=$?
printf 'perf_exit=%d\n' "$perf_status" >> "$output/manifest.txt"

quality=unusable
if [[ -s $output/perf.stat ]] && \
  awk -v interval_ms="$interval_ms" -f "$script_dir/check-stat.awk" \
    "$output/events.txt" "$output/perf.stat" > "$output/quality.txt"; then
  quality=ok
fi
if [[ ! -s $output/perf.stat ]]; then
  printf 'No perf counter output. Check stderr.log for perf installation, permissions, or event errors.\n' > "$output/quality.txt"
fi
if grep -Ei 'events were regrouped|disabl(e|es|ed|ing) (event )?group(ing|s)?|group(ing|s)?[^;]*disabl(ed|ing)|group.*different PMU|Try reorganizing the group' \
  "$output/stderr.log" "$output/perf.stat" 2>/dev/null >> "$output/quality.txt"; then
  quality=unusable
fi
if ((region)); then
  if [[ -f $control_dir/complete ]]; then
    printf 'region_handshake=completed\n' >> "$output/manifest.txt"
  else
    printf 'region_handshake=incomplete\n' >> "$output/manifest.txt"
    printf 'The measured workload did not acknowledge completion of both batch boundaries.\n' >> "$output/quality.txt"
    quality=unusable
  fi
fi
printf 'counter_quality=%s\n' "$quality" >> "$output/manifest.txt"

if ((perf_status)); then
  printf 'pmu-stat: perf or the workload exited %d; see %s\n' "$perf_status" "$output" >&2
  exit "$perf_status"
fi
if [[ $quality != ok ]]; then
  printf 'pmu-stat: measurements are unusable; see %s/quality.txt and stderr.log\n' "$output" >&2
  exit 3
fi
printf 'Validated counters in %s/perf.stat\n' "$output"
