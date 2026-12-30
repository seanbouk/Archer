#!/usr/bin/env bash
# Several benches side by side (bench.sh), then one contact sheet. Usage, one quoted argument a bench:
#   bash saturn/benches.sh <program> <sheet> "tag -DFLAG ..." "tag2 ..."      writes build/bench/<sheet>.png
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
P="$1"; SHEET="$2"; shift 2
OUT="$HERE/../build/bench"
FILES=()
for a in "$@"; do
  set -- $a
  bash "$HERE/bench.sh" "$P" "$@" >/dev/null 2>"/tmp/bench-$1.log" || echo "$1 failed: $(tail -3 /tmp/bench-$1.log)" &
  FILES+=("$OUT/$1.png")
done
wait
montage -label '%t' "${FILES[@]}" -tile "${COLS:-3}x" -geometry +4+4 -background '#333' -fill white "$OUT/$SHEET.png"
