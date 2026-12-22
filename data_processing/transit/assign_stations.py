"""
assign_stations.py  —  Step 3

1. Load corridor_od_blocks.csv (output of extract_od.py)
2. Assign each unique block centroid to its nearest station; record
   straight-line distance in km (UTM17N projection, Michigan accurate).
3. Zone assignment:
     - Non-Detroit blocks → ctycsub (county subdivision = municipality)
     - Detroit blocks     → ctycsub kept as "Detroit city" for this pass;
                            council-district split added once boundary file
                            is available (h_is_detroit / w_is_detroit flags
                            are preserved in the output for that step).
4. Catchment-pair filter:
     - Both home AND work blocks within drive catchment (24.1 km)
     - Home and work assigned to DIFFERENT stations
       (on a linear corridor this subsumes the no-backtracking rule)
5. Write corridor_od_filtered.csv — the clean input to the logit step.
"""

import numpy as np
import pandas as pd
import geopandas as gpd
from pyproj import Transformer

# ── Constants ─────────────────────────────────────────────────────────────────

INPUT_CSV  = "corridor_od_blocks.csv"
OUTPUT_CSV = "corridor_od_filtered.csv"

UTM17N = "EPSG:32617"
WGS84  = "EPSG:4326"

CATCHMENT_DRIVE_KM = 24.1

STATIONS = [
    {"name": "Ann Arbor",        "idx": 0, "lat": 42.2792, "lon": -83.7312},
    {"name": "Dearborn",         "idx": 1, "lat": 42.3229, "lon": -83.1827},
    {"name": "Detroit (New Ctr)","idx": 2, "lat": 42.3679, "lon": -83.0726},
    {"name": "Royal Oak",        "idx": 3, "lat": 42.4890, "lon": -83.1480},
    {"name": "Troy",             "idx": 4, "lat": 42.5560, "lon": -83.1940},
    {"name": "Pontiac",          "idx": 5, "lat": 42.6381, "lon": -83.2908},
]


# ── Coordinate projection ──────────────────────────────────────────────────────

def to_utm(lats, lons):
    """Convert arrays of WGS84 lat/lon to UTM17N (x, y) in metres."""
    t = Transformer.from_crs(WGS84, UTM17N, always_xy=True)
    x, y = t.transform(lons, lats)
    return np.array(x), np.array(y)


# ── Station assignment ─────────────────────────────────────────────────────────

def assign_nearest_station(block_lats, block_lons, station_xy_m):
    """
    For each block centroid, find nearest station and return
    (station_idx array, distance_km array).

    Uses numpy broadcasting: O(N × 6) — fast for any N in this project.
    """
    bx, by = to_utm(block_lats, block_lons)           # (N,)
    sx, sy = station_xy_m                              # (6,)

    # (N, 6) distance matrix in metres
    dx = bx[:, None] - sx[None, :]
    dy = by[:, None] - sy[None, :]
    dist_m = np.sqrt(dx**2 + dy**2)

    nearest_idx  = dist_m.argmin(axis=1)              # (N,)
    nearest_dist = dist_m[np.arange(len(nearest_idx)), nearest_idx] / 1000  # km

    return nearest_idx, nearest_dist


# ── Main ──────────────────────────────────────────────────────────────────────

def main():
    print("Loading corridor_od_blocks.csv …")
    df = pd.read_csv(INPUT_CSV, dtype={
        "h_geocode": str, "w_geocode": str,
        "h_cty": str,     "w_cty": str,
        "h_ctycsub": str, "w_ctycsub": str,
    })
    print(f"  {len(df):,} O-D pairs loaded")

    # ── Project station coordinates to UTM ────────────────────────────────────
    s_lats = np.array([s["lat"] for s in STATIONS])
    s_lons = np.array([s["lon"] for s in STATIONS])
    sx, sy = to_utm(s_lats, s_lons)
    station_xy_m = (sx, sy)
    station_names = [s["name"] for s in STATIONS]

    # ── Build unique block table (home + work combined) ───────────────────────
    h_blocks = df[["h_geocode", "h_lat", "h_lon",
                   "h_ctycsub", "h_ctycsubname", "h_is_detroit"]].copy()
    h_blocks.columns = ["geocode", "lat", "lon", "ctycsub", "ctycsubname", "is_detroit"]

    w_blocks = df[["w_geocode", "w_lat", "w_lon",
                   "w_ctycsub", "w_ctycsubname", "w_is_detroit"]].copy()
    w_blocks.columns = ["geocode", "lat", "lon", "ctycsub", "ctycsubname", "is_detroit"]

    blocks = pd.concat([h_blocks, w_blocks]).drop_duplicates("geocode").reset_index(drop=True)
    print(f"  {len(blocks):,} unique blocks to assign")

    # ── Nearest-station assignment ────────────────────────────────────────────
    print("Assigning nearest stations …")
    s_idx, s_dist = assign_nearest_station(
        blocks["lat"].values,
        blocks["lon"].values,
        station_xy_m,
    )
    blocks["station_idx"]  = s_idx
    blocks["station_name"] = [station_names[i] for i in s_idx]
    blocks["dist_km"]      = s_dist.round(4)

    # Zone: Detroit blocks keep ctycsub = "Detroit city" for this pass.
    # h_is_detroit / w_is_detroit flags are preserved for council-district
    # spatial join in a later step when boundary file is available.
    blocks["zone"]      = blocks["ctycsub"]
    blocks["zone_name"] = blocks["ctycsubname"]

    # ── Join assignments back to O-D pairs ────────────────────────────────────
    print("Joining assignments to O-D pairs …")
    h_assign = blocks[["geocode", "station_idx", "station_name", "dist_km",
                        "zone", "zone_name"]].copy()
    h_assign.columns = ["h_geocode",
                         "h_station_idx", "h_station", "h_dist_km",
                         "h_zone", "h_zone_name"]

    w_assign = blocks[["geocode", "station_idx", "station_name", "dist_km",
                        "zone", "zone_name"]].copy()
    w_assign.columns = ["w_geocode",
                         "w_station_idx", "w_station", "w_dist_km",
                         "w_zone", "w_zone_name"]

    df = df.merge(h_assign, on="h_geocode", how="left")
    df = df.merge(w_assign, on="w_geocode", how="left")

    # ── Catchment-pair filter ─────────────────────────────────────────────────
    print("Applying catchment-pair filter …")
    n_before = len(df)

    in_catchment = (
        (df["h_dist_km"] <= CATCHMENT_DRIVE_KM) &
        (df["w_dist_km"] <= CATCHMENT_DRIVE_KM)
    )
    diff_station = df["h_station_idx"] != df["w_station_idx"]

    df = df[in_catchment & diff_station].reset_index(drop=True)
    n_after = len(df)

    print(f"  Before filter: {n_before:,}")
    print(f"  After filter:  {n_after:,}  ({n_after/n_before*100:.1f}% retained)")

    # ── Write output ──────────────────────────────────────────────────────────
    cols = [
        "h_geocode", "w_geocode", "S000",
        "h_lat", "h_lon", "h_cty", "h_ctycsub", "h_ctycsubname", "h_is_detroit",
        "h_station", "h_station_idx", "h_dist_km", "h_zone", "h_zone_name",
        "w_lat", "w_lon", "w_cty", "w_ctycsub", "w_ctycsubname", "w_is_detroit",
        "w_station", "w_station_idx", "w_dist_km", "w_zone", "w_zone_name",
    ]
    df[cols].to_csv(OUTPUT_CSV, index=False)

    # ── Summary ───────────────────────────────────────────────────────────────
    print(f"\nFiltered O-D pairs:  {len(df):,}")
    print(f"Total jobs (S000):   {df['S000'].sum():,}")
    print(f"\nStation pair volumes (top 10 by job count):")
    pairs = (df.groupby(["h_station", "w_station"])["S000"]
               .sum().sort_values(ascending=False).head(10))
    for (h, w), v in pairs.items():
        print(f"  {h:<22} → {w:<22}  {v:>8,}")

    print(f"\nWritten to: {OUTPUT_CSV}")


if __name__ == "__main__":
    main()
