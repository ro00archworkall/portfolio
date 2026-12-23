# City map

Builds `website/public/projects/permits/citymap/`: the city map shown by the City Map button on `/permits`
(`map_clusters.html`) and one detail view per cluster (`clusters/NN.svg`).

```
data_processing/permits/citymap/build.sh      # runs everything below, about 15 s
```

| Step | File | What it does | Output |
|---|---|---|---|
| 0 | `../massing/` (C++), `--true-north` | Draws every permit without turning its lot, so drawings keep the city's orientation and can sit side by side | `cache/cpp/drawings/`, `cache/cpp/run.log` |
| 1 | `index.cpp` | Finds where each drawing sits on the map (matches its pink lot to the real parcel; C++) | `cache/drawings_index.json` |
| 2 | `clusters.cpp` | Groups permits with the growing-circle rule (C++; rule and settings in the file); every cluster gets an outline on the map | `cache/clusters.json` |
| 3 | `cluster_view.cpp` | One picture per cluster: its drawings among every existing building and the paved roads around them (C++) | `clusters/NN.svg` in the output folder (NN = cluster id, ranked by units) |
| 4 | `map.cpp` + `map_page.html` | The city map page: neighborhoods, river, permit dots, cluster outlines with unit tags; clicking a cluster opens its view (C++; shape operations with Clipper2, in `clipper2/`; the page's HTML/CSS/JS is the template `map_page.html`) | `public/citymap-prototype/map_clusters.html` |

Inputs:
- `../massing/` code and its `data/` download cache (parcels, buildings, surfaces, streets; filled by the C++).
- `data/detroit_neighborhoods.geojson` (City of Detroit) and `data/water_census_tiger.geojson` (US Census:
  rivers and ponds, US side only).
- `data/water_osm.geojson`: the Detroit River, Rouge River and Lake St. Clair on both sides of the border,
  from OpenStreetMap (made once by `osm_water.py`; its header lists the queries). The Census layer stops at
  the international border, which left a straight edge where Canada's shore should be.
- `website/public/projects/permits/permits_passed.csv` (the hourly permit list).

`cache/` holds intermediate files and downloads for step 3 (existing buildings, paved surfaces); it is
not in git and is refilled by the build.

The map is drawn in "view C" (from the south-east, river at the bottom). The drawings and cluster views
keep the site cards' view.
