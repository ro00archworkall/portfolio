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

# 0. the C++ drawings, from a private build of massing/ (its data/ folder is shared, not copied)
cd "$CACHE/cpp"
ln -sfn "$MASSING/data" data
g++ -std=c++17 -O1 -I"$MASSING" "$MASSING/main.cpp" -o massing
rm -rf drawings && mkdir drawings      # made here so a period with no permits yet (early January) still builds
./massing --csv="$CSV" --scaled --true-north --out=drawings --all       >  run.log
./massing --csv="$CSV" --scaled --true-north --out=drawings --composite >> run.log
rm -rf drawings/townhome_buildings drawings/context_test
echo "0. $(find drawings -name '*.svg' | wc -l | tr -d ' ') drawings"

# 1-2. index and clusters
cd "$HERE"
g++ -std=c++17 -O1 -I"$MASSING" index.cpp -o "$CACHE/index"
"$CACHE/index" "$CACHE/cpp/drawings" "$MASSING/data" "$CACHE/cpp/run.log" "$CACHE/drawings_index.json"
g++ -std=c++17 -O1 -I"$MASSING" clusters.cpp -o "$CACHE/clusters"
"$CACHE/clusters" "$CACHE/drawings_index.json" --out="$CACHE/clusters.json" | tail -1

# 3. one view per cluster
rm -f "$OUT"/clusters/*.svg
g++ -std=c++17 -O1 -I"$MASSING" cluster_view.cpp -o "$CACHE/cluster_view"
for id in $(grep -o '"id": [0-9]*' "$CACHE/clusters.json" | grep -o '[0-9]*$'); do   # every cluster gets a view
  "$CACHE/cluster_view" "$CACHE/clusters.json" "$CACHE/drawings_index.json" "$id" "$CACHE/city" "$OUT/clusters" > /dev/null
done
echo "3. $(ls "$OUT"/clusters/*.svg | wc -l | tr -d ' ') cluster views"

# 4. the map page
g++ -std=c++17 -O1 -I"$MASSING" -Iclipper2/include map.cpp clipper2/src/clipper.engine.cpp \
  clipper2/src/clipper.offset.cpp clipper2/src/clipper.rectclip.cpp -o "$CACHE/map"
"$CACHE/map" data/detroit_neighborhoods.geojson data/water_census_tiger.geojson,data/water_osm.geojson \
  "$CACHE/drawings_index.json" "$CACHE/clusters.json" "$MASSING/data" "$CACHE/cpp/run.log" \
  "$OUT/clusters" "$OUT/map_clusters.html" "$CSV" map_page.html
