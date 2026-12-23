# Commuter rail model

Estimates how many commuters would ride a commuter rail line between Ann Arbor, Dearborn, Detroit, Royal Oak, Troy and Pontiac. It produces the data shown on the [/transit](https://davidrsite.vercel.app/transit) page.

This is an exploratory model. Its numbers show what its assumptions imply. They are not a ridership forecast.

![Commuting flows around Ann Arbor on the transit page's map, with the rail line running east to Dearborn and Detroit](../../docs/transit-flows.jpg)

## What it produces

| File                    | Contents                                                                                           |
| ----------------------- | -------------------------------------------------------------------------------------------------- |
| `transit_flows.json`    | For each pair of zones: commuters, and the estimated share and number using each way of travelling |
| `rail_corridor.geojson` | The rail line, for the page's map                                                                  |

The website reads both from `website/public/projects/transit/`. The scripts also write several intermediate tables, which are too large to keep in this repository.

## How it works

The model starts from the Census Bureau's count of commuters between every pair of census blocks in Michigan, and asks of each pair how its commuters would split between seven ways of travelling if the rail line existed.

1. Each census block is given a zone: its municipality, or its city council district if it is in Detroit.
2. Each block is given its nearest station of the six, and a distance to it.
3. A pair of blocks is kept only if home and work are both within 15 miles of a station, and their stations differ.
4. For each remaining pair, the model works out the time and money cost of seven ways of making the trip: rail reached on foot, rail reached by bicycle, rail reached by car, driving all the way, walking, cycling, and local transit.
5. Those costs are turned into shares with a multinomial logit.
6. Riders for the pair are its commuters multiplied by the combined share of the three rail options.
7. Riders are added up three ways: by pair of stations, by home zone and by work zone. The three totals must match.

The result the model shows, in the data the page uses, is about 35,300 rail riders a day.

Distances are straight lines multiplied by 1.3 to stand for real routes. Rail times come from the track's length and speed limits between stations. The full method is written out in `MODEL_PSEUDOCODE.md`, and every setting with its source is at the top of `run_logit.py`.

The scripts, in the order they run:

| Step | Script                | Reads                                                                           | Writes                                                     |
| ---- | --------------------- | ------------------------------------------------------------------------------- | ---------------------------------------------------------- |
| 1    | `extract_od.py`       | `mi_od_main_JT01_2021.csv`, `mi_xwalk.csv.gz`                                   | `corridor_od_blocks.csv`                                   |
| 2    | `assign_stations.py`  | `corridor_od_blocks.csv`                                                        | `corridor_od_filtered.csv`                                 |
| 3    | `add_times.py`        | `corridor_track_segments.csv`                                                   | `corridor_with_times.csv`                                  |
| 4    | `run_logit.py`        | `corridor_od_filtered.csv`, `corridor_with_times.csv`                           | `corridor_od_logit.csv` and three `output_*.csv` summaries |
| 5    | `generate_exports.py` | `corridor_od_logit.csv`, `mi_xwalk.csv.gz`, `detroit_council_districts.geojson` | `transit_flows.json`                                       |

Two scripts sit outside that chain. `fetch_rail_relations.py` downloads the rail line from OpenStreetMap and writes `rail_corridor.geojson` into the website. `place_stations.py` finds each station's mile position along the track; those positions were used to build `corridor_track_segments.csv` by hand.

## Files

| File                                | Contents                                                    |
| ----------------------------------- | ----------------------------------------------------------- |
| The seven `.py` scripts             | As described above                                          |
| `MODEL_PSEUDOCODE.md`               | The method, step by step, with its current settings         |
| `corridor_track_segments.csv`       | Track lengths and speed limits between stations             |
| `detroit_council_districts.geojson` | Detroit's council district outlines, used for zones         |

## Running it

Run the five scripts from this folder in the order above, then copy `transit_flows.json` to `website/public/projects/transit/`.

It needs Python 3 with `pandas`, `numpy`, `geopandas`, `shapely`, `duckdb` and `requests`.

The two census files are too large for this repository. Download them from the Census Bureau's LODES8 data for Michigan, at `https://lehd.ces.census.gov/data/lodes/LODES8/mi/`:

- `od/mi_od_main_JT01_2021.csv.gz`: commuters between each pair of census blocks, 2021. Unzip it; step 1 reads the `.csv`.
- `mi_xwalk.csv.gz`: the lookup from census block to county, municipality and coordinates.

## Limits

- The model has not been checked against any real count of riders. Its settings are standard published figures, not values measured for this corridor. The one exception is local transit, which was set so that its share matches a Census survey figure.
- It covers trips between home and work only, as counted in 2021. It leaves out every other reason to travel.
- The fare, the time between trains, parking prices and travel speeds are assumptions.
- Rail times assume trains run at the track's speed limits.
- A check described at the end of `MODEL_PSEUDOCODE.md`, on whether treating the three rail options as independent overstates rail's share, has not been run.
- The scripts have not been run from start to finish since they were moved into this repository.
- No script here produces two of the files the page uses, `municipalities.geojson` and `tracts.geojson`.
- Four station positions in the website's `transit_flows.json` were adjusted after the last run, so a fresh run places those stations slightly differently.

## Credits

- Commuting counts come from the U.S. Census Bureau's LODES8 data.
- Rail lines used to place the stations come from the U.S. Department of Transportation's North American Rail Network.
- The rail line on the map comes from OpenStreetMap contributors.
- Council district outlines come from the City of Detroit's open data portal.
- The value of travel time comes from the U.S. Department of Transportation's 2023 guidance, the cost of driving from the American Automobile Association's "Your Driving Costs" for 2024, and the effort of cycling from Wardman, Tight and Page (2007).
