# Transit ridership model

Estimates how many commuters would ride a commuter rail line between Ann Arbor, Detroit
and Pontiac. It produces the data shown on the /transit page of the website.

This is an exploratory model. Its numbers show what the model's assumptions imply. They are
not a ridership forecast. The assumptions are listed in `MODEL_PARAMETERS.txt` and the method
is written out in `MODEL_PSEUDOCODE.md`.

## Running it

Run each script from this folder, in this order.

| Step | Script | Reads | Writes |
|---|---|---|---|
| 1 | `extract_od.py` | `mi_od_main_JT01_2021.csv`, `mi_xwalk.csv.gz` | `corridor_od_blocks.csv` |
| 2 | `assign_stations.py` | `corridor_od_blocks.csv` | `corridor_od_filtered.csv` |
| 3 | `add_times.py` | `corridor_track_segments.csv` | `corridor_with_times.csv` |
| 4 | `run_logit.py` | `corridor_od_filtered.csv`, `corridor_with_times.csv` | `corridor_od_logit.csv` and three `output_*.csv` summaries |
| 5 | `generate_exports.py` | `corridor_od_logit.csv`, `mi_xwalk.csv.gz`, `detroit_council_districts.geojson` | `transit_flows.json` |

After step 5, copy `transit_flows.json` to `website/public/projects/transit/`.

Two scripts sit outside that chain:

- `fetch_rail_relations.py` downloads the rail line from OpenStreetMap and writes
  `website/public/projects/transit/rail_corridor.geojson`.
- `place_stations.py` finds each station's mile position along the track and writes
  `station_mileposts.csv`. Those positions were used to build `corridor_track_segments.csv` by hand.

## Input data

The two census files are too large for this repository. Download them from the Census Bureau's
LODES8 data for Michigan, at `https://lehd.ces.census.gov/data/lodes/LODES8/mi/`:

- `od/mi_od_main_JT01_2021.csv.gz`: commuters between each pair of census blocks, 2021.
  Unzip it; step 1 reads the `.csv`.
- `mi_xwalk.csv.gz`: the lookup from census block to county, municipality and coordinates.

`corridor_track_segments.csv` (track lengths and speed limits) and
`detroit_council_districts.geojson` are small and are kept here.

## Requirements

Python 3 with `pandas`, `numpy`, `geopandas`, `shapely`, `duckdb` and `requests`.

## Known gaps

- `website/public/projects/transit/municipalities.geojson` and `tracts.geojson` are not produced by any
  script here.
- Four station coordinates in the website's `transit_flows.json` were adjusted after step 5 last
  ran, so a fresh run places those stations slightly differently.
