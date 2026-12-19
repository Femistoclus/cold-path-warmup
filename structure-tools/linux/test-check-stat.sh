#!/bin/sh
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
temp=$(mktemp -d "${TMPDIR:-/tmp}/coldpath-parser.XXXXXXXX")
trap 'rm -f "$temp/events.txt"; rmdir "$temp"' 0
printf '%s\n' cycles instructions > "$temp/events.txt"

check() {
  name=$1 interval=$2 expected=$3 reason=$4
  status=0
  report=$(awk -v interval_ms="$interval" -f "$script_dir/check-stat.awk" "$temp/events.txt" -) || status=$?
  if [ "$status" -ne "$expected" ] || ! printf '%s\n' "$report" | grep -Fq "$reason"; then
    printf 'FAIL %s (exit %s, expected %s)\n%s\n' "$name" "$status" "$expected" "$report" >&2
    exit 1
  fi
  printf 'PASS %s\n' "$name"
}

check 'valid zero' 0 0 'report 100% coverage' <<'EOF'
0;;cycles:u;1234;100.00;;
1;;instructions:u;1234;100.00;;
EOF

check 'unsupported event' 0 1 '<not supported>' <<'EOF'
<not supported>;;cycles;0;100.00;;
1;;instructions;1234;100.00;;
EOF

check 'event was not counted' 0 1 '<not counted>' <<'EOF'
0;;cycles;1234;100.00;;
<not counted>;;instructions;0;100.00;;
EOF

check 'zero without counter runtime' 0 1 'no positive counter runtime' <<'EOF'
0;;cycles;0;100.00;;
1;;instructions;1234;100.00;;
EOF

check 'incomplete group' 0 1 'Missing result for instructions at total.' <<'EOF'
1;;cycles;1234;100.00;;
EOF

check 'multiplexed counter' 0 1 'got 73.25' <<'EOF'
1;;cycles;1234;73.25;;
1;;instructions;1234;100.00;;
EOF

check 'valid intervals' 1000 0 'report 100% coverage' <<'EOF'
# perf stat interval output
1.000000000;0;;cycles;1234;100.00;;
1.000000000;1;;instructions;1234;100.00;;
2.000000000;2;;cycles;2345;100.00;;
2.000000000;3;;instructions;2345;100.00;;
EOF

check 'incomplete interval' 1000 1 'Missing result for instructions at 2.000000000.' <<'EOF'
1.000000000;0;;cycles;1234;100.00;;
1.000000000;1;;instructions;1234;100.00;;
2.000000000;2;;cycles;2345;100.00;;
EOF
