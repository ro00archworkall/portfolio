#!/bin/bash
# Build one city map for each period the page offers a map for (website/src/pages/permits.astro, MAP_OF):
#   ytd   1 January of this year to today     -> website/public/projects/permits/citymap/ytd/
#   12m   the past 12 months                  -> website/public/projects/permits/citymap/12m/
# For each period: filter_dates.cpp copies the permit file keeping only that period's permits, then
# build.sh draws the map from that copy. Vercel runs this in every build (package.json "build").
set -euo pipefail
export TZ=America/Detroit                 # "today" is Detroit's day, as it is in a Detroit visitor's browser
HERE="$(cd "$(dirname "$0")" && pwd)"
MASSING="$(cd "$HERE/../massing" && pwd)"
SITE="$(cd "$HERE/../../../website/public/projects/permits" && pwd)"
mkdir -p "$HERE/cache"
g++ -std=c++17 -O1 -I"$MASSING" "$HERE/filter_dates.cpp" -o "$HERE/cache/filter_dates"
for period in ytd 12m; do
  "$HERE/cache/filter_dates" "$SITE/permits_passed.csv" "$HERE/cache/permits_$period.csv" "$period"
  bash "$HERE/build.sh" "$HERE/cache/permits_$period.csv" "$SITE/citymap/$period"
done
