# City map

Places the permit drawings on a map of Detroit and groups nearby permits into clusters. It produces the map opened by the City Map button on the [/permits](https://davidrsite.vercel.app/permits) page. This is the third of the three parts described in the [permit tracker's document](..).

![The city map, with permits as dots and clusters outlined](../../../docs/city-map.jpg)

## What it produces

| Output              | Contents                                                                                                                   |
| ------------------- | -------------------------------------------------------------------------------------------------------------------------- |
| `map_clusters.html` | The city map page: neighborhoods, the river, one dot per permit, and an outline with a unit count around each cluster      |
| `clusters/NN.svg`   | One detail view per cluster: its drawings among every existing building and the paved roads around them. NN is the cluster's number, ranked by units |

A map is built for each of two periods, year to date and the past 12 months. Each goes in its own folder, `citymap/ytd/` and `citymap/12m/`, inside `website/public/projects/permits/`. Neither is saved in this repository. They are rebuilt every time the website is built.

## How it works

`build_periods.sh` runs once per period: `filter_dates.cpp` copies the permit file keeping only that period's permits, then `build.sh` draws a map from that copy.

`build.sh` runs five steps in order.

| Step | File                        | What it does                                                                                                                                             |
| ---- | --------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0    | The program in `../massing` | Draws every permit again without turning its lot, so the drawings keep the city's orientation and can sit side by side                                  |
| 1    | `index.cpp`                 | Finds where each drawing sits on the map, by matching the lot in the drawing to the real lot                                                             |
| 2    | `clusters.cpp`              | Groups permits into clusters with the growing-circle rule described below                                                                                |
| 3    | `cluster_view.cpp`          | Draws one picture per cluster                                                                                                                            |
| 4    | `map.cpp`, `map_page.html`  | Builds the city map page. Clicking a cluster opens its picture. `map_page.html` is the page's template, and the program fills in its marked places       |

The growing-circle rule: a circle is drawn around a site and grown one ring at a time. At each ring the program tests whether enough permits, or enough units, are inside. The bar rises with every ring, so the farther out the circle reaches, the more it must hold. Two apartment buildings some distance apart can pass where two houses the same distance apart cannot. The circle keeps what was inside its largest passing ring. Every site gets its own circle, and circles that share a site are merged into one cluster. Distance is measured between the edges of lots, not their centers. A site that joins no other is left as a single dot.

On the map, each cluster's outline is its lots grown outward until every cluster has the same area to click, whatever its real size. Where two outlines would overlap, each keeps the part nearer its own cluster.

The map is drawn as seen from the south-east, with the river at the bottom. The drawings and cluster pictures keep the view used on the permits page.

## Files

| File or folder                       | Contents                                                                                                             |
| ------------------------------------ | -------------------------------------------------------------------------------------------------------------------- |
| `build_periods.sh`                   | Builds one map for each period                                                                                       |
| `filter_dates.cpp`                   | Copies the permit file, keeping the permits issued in one period                                                     |
| `build.sh`                           | Compiles and runs the five steps                                                                                     |
| `index.cpp`                          | Step 1                                                                                                               |
| `clusters.cpp`                       | Step 2. The rule's settings are at the top of the file                                                               |
| `cluster_view.cpp`                   | Step 3                                                                                                               |
| `map.cpp`                            | Step 4                                                                                                               |
| `map_page.html`                      | The map page's HTML, CSS and JavaScript, as a template                                                               |
| `osm_water.py`                       | Run once, by hand, to make `data/water_osm.geojson`. The queries it used are listed at its top                       |
| `data/detroit_neighborhoods.geojson` | Neighborhood outlines                                                                                                |
| `data/water_census_tiger.geojson`    | Rivers and ponds on the United States side                                                                           |
| `data/water_osm.geojson`             | The Detroit River, the Rouge River and Lake St. Clair on both sides of the border                                    |
| `clipper2/`                          | The Clipper2 library, used to merge lots, grow outlines and resolve overlaps                                         |

Two water files are needed because the Census file stops at the international border, which left a straight edge where Canada's shore should be.

## Running it

```
./build_periods.sh
```

It needs a C++17 compiler (`g++`) and `curl`, and it needs `permits_passed.csv` to be in the website's permit folder. It reuses the responses saved by the drawing program in `../massing/data/`, and keeps its own downloads and intermediate files in a `cache/` folder that is not saved in this repository.

## Limits

- The numbers in the growing-circle rule (the ring width, the largest circle, and how fast the bar rises) are first settings chosen by eye. They have not been tested against any outside definition of a development cluster.
- A cluster is named after one of its roads. Which road names a cluster formed by merging is not settled.
- Existing buildings in the cluster pictures come from the city's 2020 record.
- Everything stated under Limits for the drawing program applies here too, since the buildings shown are its drawings.

## Credits

- Neighborhood outlines, existing buildings and paved surfaces come from the City of Detroit's open data portal.
- Water on the United States side comes from the U.S. Census Bureau's TIGER files.
- Water on both sides of the border comes from OpenStreetMap contributors.
- [Clipper2](https://github.com/AngusJohnson/Clipper2) by Angus Johnson, under the Boost Software License. Its license file is in `clipper2/`.
