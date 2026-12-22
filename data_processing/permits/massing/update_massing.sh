#!/bin/bash
# Draw every permit in website/public/projects/permits/permits_passed.csv as an at-scale SVG into
# website/public/projects/permits/massing/ (read by website/src/pages/permits.astro at build time).
# Run by Vercel's build (vercel_cards.sh) since 2026-10-21; the Pi used to run it hourly.
# Works on the Mac too, for local development.
set -euo pipefail
cd "$(dirname "$0")"                                   # data_processing/permits/massing/

# 1. Compile only when the source changed (a hash of all source files, kept in .build-hash).
SRC="geometry.h csv.h parcel.h massing.h site.h context.h render.h main.cpp"
HASH=$(cat $SRC | { sha256sum 2>/dev/null || shasum -a 256; } | cut -c1-64)
if [ ! -x massing ] || [ "$(cat .build-hash 2>/dev/null)" != "$HASH" ]; then
  # -O1 and an eager compiler garbage collector: -O2 runs the Pi (1 GB RAM) out of memory
  g++ -std=c++17 -O1 --param ggc-min-expand=10 --param ggc-min-heapsize=16384 -I. main.cpp -o massing
  echo "$HASH" > .build-hash
fi

# 2. Forget failed downloads (empty files, or the city's error replies) so they retry.
mkdir -p data
find data -name '*.json' -size 0 -delete
{ grep -l '"error"' data/*.json 2>/dev/null || true; } | xargs rm -f   # grep finding nothing is fine

# 3. Draw everything into a fresh folder, then swap it in (drops drawings of removed permits).
SITE=../../../website/public/projects/permits
CSV=$SITE/permits_passed.csv
OUT=$SITE/massing
NEW=$OUT.new
rm -rf "$NEW"
./massing --csv="$CSV" --scaled --out="$NEW" --all       > /dev/null
./massing --csv="$CSV" --scaled --out="$NEW" --composite > /dev/null
rm -rf "$NEW/townhome_buildings" "$NEW/context_test"      # the page doesn't use these
rm -rf "$OUT"
mv "$NEW" "$OUT"
echo "massing: $(find "$OUT" -name '*.svg' | wc -l | tr -d ' ') drawings"
