#!/usr/bin/env bash
# Build a test copy of a Saturn program (-DBENCH plus any extra flags), boot it headless in Mednafen
# and save a screenshot. The normal build in build/saturn is left alone.
# Usage (from Windows): wsl -d Ubuntu-24.04 -- bash saturn/bench.sh [program] [tag] [extra cflags...]
#   writes build/bench/<tag>.png.  DELAY=<seconds before the shot> (default 24; the BIOS takes ~15)
set -euo pipefail
PROGRAM="${1:-boot}"
TAG="${2:-bench}"
shift 2 || true
REPO="$(cd "$(dirname "$0")/.." && pwd)"
# one folder per tag, so benches with different flags can run side by side
WORK="$HOME/archer-bench/$TAG"

source "$HOME/.yaul.env"

mkdir -p "$WORK"
rsync -a --delete --exclude build/ "$REPO/saturn/$PROGRAM/" "$WORK/$PROGRAM/"
cp "$REPO"/src/lighting/*.c "$REPO"/src/lighting/*.h "$REPO"/src/cave/*.c "$REPO"/src/cave/*.h "$WORK/$PROGRAM/"
# make has no header dependencies, and rsync keeps mtimes: rebuild everything
touch "$WORK/$PROGRAM"/gen/* "$WORK/$PROGRAM"/*.c
EXTRA_CFLAGS="-DBENCH $*" make -C "$WORK/$PROGRAM" -j"$(nproc)" >/dev/null

OUT="$REPO/build/bench"
mkdir -p "$OUT"
bash "$REPO/saturn/shots.sh" "$WORK/$PROGRAM/$PROGRAM.cue" "$OUT/tmp-$TAG" 1 1 "${DELAY:-24}" >/dev/null
mv "$OUT/tmp-$TAG/shot1.png" "$OUT/$TAG.png"
rmdir "$OUT/tmp-$TAG"
echo "$OUT/$TAG.png"
