#!/bin/bash
# Build the city map: website/public/projects/permits/citymap/ (map_clusters.html + clusters/NN.svg).
# Run from anywhere: data_processing/permits/citymap/build.sh
# Vercel runs this in every build, right after the cards (package.json "build"), so the map follows the
# Pi's hourly permit list; massing/data/ is already filled by then. The output is not in git. If any step
# fails, the build fails and Vercel keeps serving the last good deployment.
#
#   0. C++ (massing/, with --true-north): every permit drawing, unturned, so it can sit on a map
#   1. index.cpp          where each drawing sits on the map (C++)      -> cache/drawings_index.json
#   2. clusters.cpp       David's growing-circle cluster rule (C++)      -> cache/clusters.json
#   3. cluster_view.cpp   each cluster among existing buildings (C++)    -> <output folder>/clusters/
#   4. map.cpp            the city map page (C++; page template map_page.html) -> <output folder>/map_clusters.html
#
# Inputs: ../massing/ (code + its data/ download cache) and data/ here (neighborhoods, water).
# Downloads (existing buildings, paved surfaces) are cached in cache/ here (not in git).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
MASSING="$(cd "$HERE/../massing" && pwd)"                                  # the drawing program
SITE="$(cd "$HERE/../../../website/public/projects/permits" && pwd)"      # the website's permit folder
CACHE="$HERE/cache"
CSV="${1:-$SITE/permits_passed.csv}"     # the permits to draw: all of them, or one period's (filter_dates.cpp)
OUT="${2:-$SITE/citymap}"                # where this map goes
mkdir -p "$CACHE/cpp" "$CACHE/city" "$OUT/clusters"

# Each program is compiled only when its source changed since it was last compiled (the same rule as
# massing/update_massing.sh). build_periods.sh runs this script once per period, so without the rule
# every program was compiled again for each period although its source was the same.
#   hash_of <files>                          one fingerprint of those files' contents
#   compile <program> <fingerprint> <g++ arguments>   compiles unless <program> was made from that fingerprint
hash_of() { cat "$@" | { sha256sum 2>/dev/null || shasum -a 256; } | cut -c1-64; }
compile() {
  local program="$1" hash="$2"; shift 2
  if [ -x "$program" ] && [ "$(cat "$program.hash" 2>/dev/null)" = "$hash" ]; then return; fi
  g++ -std=c++17 -O1 -I"$MASSING" "$@" -o "$program"
  echo "$hash" > "$program.hash"
}
MASSING_SRC="geometry.h csv.h parcel.h massing.h site.h context.h render.h main.cpp"   # as in update_massing.sh
SHARED="$(cd "$MASSING" && hash_of $MASSING_SRC)"      # every program here includes massing/'s headers

# 0. the C++ drawings, run from a folder of their own (massing/'s data/ folder is shared, not copied).
#    The drawing program is the one the cards step already compiled (massing/massing), if it was made
#    from the current source; otherwise it is compiled here.
cd "$CACHE/cpp"
ln -sfn "$MASSING/data" data
DRAW="$MASSING/massing"
if [ ! -x "$DRAW" ] || [ "$(cat "$MASSING/.build-hash" 2>/dev/null)" != "$SHARED" ]; then
  DRAW="$CACHE/cpp/massing"
  compile "$DRAW" "$SHARED" "$MASSING/main.cpp"
fi
rm -rf drawings && mkdir drawings      # made here so a period with no permits yet (early January) still builds
"$DRAW" --csv="$CSV" --scaled --true-north --out=drawings --all       >  run.log
"$DRAW" --csv="$CSV" --scaled --true-north --out=drawings --composite >> run.log
rm -rf drawings/townhome_buildings drawings/context_test
echo "0. $(find drawings -name '*.svg' | wc -l | tr -d ' ') drawings"

# 1-2. index and clusters
cd "$HERE"
compile "$CACHE/index" "$SHARED$(hash_of index.cpp)" index.cpp
"$CACHE/index" "$CACHE/cpp/drawings" "$MASSING/data" "$CACHE/cpp/run.log" "$CACHE/drawings_index.json"
compile "$CACHE/clusters" "$SHARED$(hash_of clusters.cpp)" clusters.cpp
"$CACHE/clusters" "$CACHE/drawings_index.json" --out="$CACHE/clusters.json" | tail -1

# 3. one view per cluster
rm -f "$OUT"/clusters/*.svg
compile "$CACHE/cluster_view" "$SHARED$(hash_of cluster_view.cpp)" cluster_view.cpp
for id in $(grep -o '"id": [0-9]*' "$CACHE/clusters.json" | grep -o '[0-9]*$'); do   # every cluster gets a view
  "$CACHE/cluster_view" "$CACHE/clusters.json" "$CACHE/drawings_index.json" "$id" "$CACHE/city" "$OUT/clusters" > /dev/null
done
echo "3. $(ls "$OUT"/clusters/*.svg | wc -l | tr -d ' ') cluster views"

# 4. the map page
compile "$CACHE/map" "$SHARED$(hash_of map.cpp $(find clipper2 -type f | sort))" -Iclipper2/include map.cpp \
  clipper2/src/clipper.engine.cpp clipper2/src/clipper.offset.cpp clipper2/src/clipper.rectclip.cpp
"$CACHE/map" data/detroit_neighborhoods.geojson data/water_census_tiger.geojson,data/water_osm.geojson \
  "$CACHE/drawings_index.json" "$CACHE/clusters.json" "$MASSING/data" "$CACHE/cpp/run.log" \
  "$OUT/clusters" "$OUT/map_clusters.html" "$CSV" map_page.html
