"""
generate_exports.py  —  Website data export (municipality/district level)

Produces transit_flows.json for the flow map visualization.
Upload this file to your site's public/Transit/ directory.

Contains:
  flows    — zone-to-zone O-D pairs (≥ 2 rail riders), with
             home/work centroids and riders by mode
  stations — 6 corridor station markers
  meta     — summary counts
"""

import json
import pandas as pd
import geopandas as gpd
import duckdb
from shapely.geometry import Point, shape

THRESHOLD = 3   # minimum rail riders to include a flow

# ── 1. Detroit council district polygon centroids ─────────────────────────────

with open("detroit_council_districts.geojson") as f:
    districts_raw = json.load(f)

district_centroids = {}
for feat in districts_raw["features"]:
    d = int(feat["properties"]["district_number"])
    centroid = shape(feat["geometry"]).centroid
    district_centroids[f"Detroit District {d}"] = {
        "lat": round(centroid.y, 5),
        "lon": round(centroid.x, 5),
    }

# ── 2. Spatial join: Detroit blocks → council district ────────────────────────

districts_gdf = gpd.read_file("detroit_council_districts.geojson").to_crs("EPSG:4326")

con = duckdb.connect()
det_blocks = con.execute("""
    SELECT tabblk2020,
           CAST(blklatdd AS DOUBLE) AS lat,
           CAST(blklondd AS DOUBLE) AS lon
    FROM read_csv_auto('mi_xwalk.csv.gz', all_varchar=true)
    WHERE ctycsub = '2616322000'
""").df()
con.close()

det_blocks["geometry"] = [Point(r.lon, r.lat) for r in det_blocks.itertuples()]
det_gdf = gpd.GeoDataFrame(det_blocks, crs="EPSG:4326")

joined = gpd.sjoin(det_gdf, districts_gdf[["district_number", "geometry"]],
                   how="left", predicate="within")

unmatched = joined[joined["district_number"].isna()]
if len(unmatched):
    fb = gpd.sjoin_nearest(
        det_gdf.loc[unmatched.index].to_crs("EPSG:32617"),
        districts_gdf[["district_number", "geometry"]].to_crs("EPSG:32617"),
        how="left",
    )
    joined.loc[unmatched.index, "district_number"] = fb["district_number"].values

block_to_district = joined.set_index("tabblk2020")["district_number"].to_dict()

# ── 3. Zone lookup + non-Detroit centroids ────────────────────────────────────

con2 = duckdb.connect()
xwalk = con2.execute("""
    SELECT tabblk2020, ctycsub, ctycsubname,
           CAST(blklatdd AS DOUBLE) AS lat,
           CAST(blklondd AS DOUBLE) AS lon
    FROM read_csv_auto('mi_xwalk.csv.gz', all_varchar=true)
    WHERE CAST(blklatdd AS DOUBLE) BETWEEN 42.06 AND 42.86
      AND CAST(blklondd AS DOUBLE) BETWEEN -84.03 AND -82.78
""").df()
con2.close()

def zone_label(row):
    if row["ctycsub"] == "2616322000":
        d = block_to_district.get(row["tabblk2020"])
        return f"Detroit District {int(d)}" if pd.notna(d) else "Detroit (other)"
    return row["ctycsubname"]

xwalk["zone"] = xwalk.apply(zone_label, axis=1)

non_det = xwalk[xwalk["ctycsub"] != "2616322000"]
zone_centroids = (
    non_det.groupby("zone")
    .agg(lat=("lat", "mean"), lon=("lon", "mean"))
    .round(5)
    .to_dict("index")
)
zone_centroids.update(district_centroids)

# ── 4. Aggregate logit output to zone pairs ───────────────────────────────────

block_zone = xwalk.set_index("tabblk2020")["zone"].to_dict()

logit = pd.read_csv("corridor_od_logit.csv",
                    dtype={"h_geocode": str, "w_geocode": str})
logit["h_zone"] = logit["h_geocode"].map(block_zone)
logit["w_zone"]  = logit["w_geocode"].map(block_zone)
logit["rail_walk_riders"]  = logit["S000"] * logit["P_rail_walk"]
logit["rail_bike_riders"]  = logit["S000"] * logit["P_rail_bike"]
logit["rail_drive_riders"] = logit["S000"] * logit["P_rail_drive"]
logit["drive_riders"]      = logit["S000"] * logit["P_drive"]
logit["walk_riders"]       = logit["S000"] * logit["P_walk"]
logit["bike_riders"]       = logit["S000"] * logit["P_bike"]
logit["local_riders"]      = logit["S000"] * logit["P_loc"]

pairs = (
    logit.groupby(["h_zone", "w_zone"])
    .agg(
        rail_riders      =("riders",           "sum"),
        rail_walk_riders =("rail_walk_riders", "sum"),
        rail_bike_riders =("rail_bike_riders", "sum"),
        rail_drive_riders=("rail_drive_riders","sum"),
        drive_riders     =("drive_riders",     "sum"),
        walk_riders      =("walk_riders",      "sum"),
        bike_riders      =("bike_riders",      "sum"),
        local_riders     =("local_riders",     "sum"),
        total_jobs       =("S000",             "sum"),
    )
    .reset_index()
)

pairs = pairs[pairs["rail_riders"] >= THRESHOLD].sort_values(
    "rail_riders", ascending=False
)

# Dominant station per zone — rider-weighted
h_stn = (
    logit.groupby(["h_zone", "h_station"])["riders"].sum()
    .reset_index().sort_values("riders", ascending=False)
    .drop_duplicates("h_zone")
    .set_index("h_zone")["h_station"]
)
w_stn = (
    logit.groupby(["w_zone", "w_station"])["riders"].sum()
    .reset_index().sort_values("riders", ascending=False)
    .drop_duplicates("w_zone")
    .set_index("w_zone")["w_station"]
)
pairs["h_station"] = pairs["h_zone"].map(h_stn)
pairs["w_station"] = pairs["w_zone"].map(w_stn)

# ── 5. Build output ───────────────────────────────────────────────────────────

flows = []
skipped = 0
for _, r in pairs.iterrows():
    h = zone_centroids.get(r["h_zone"])
    w = zone_centroids.get(r["w_zone"])
    if not h or not w:
        skipped += 1
        continue
    flows.append({
        "h_zone":            r["h_zone"],
        "h_lat":             h["lat"],
        "h_lon":             h["lon"],
        "h_station":         r["h_station"],
        "w_zone":            r["w_zone"],
        "w_lat":             w["lat"],
        "w_lon":             w["lon"],
        "w_station":         r["w_station"],
        "rail_riders":       round(float(r["rail_riders"]),       1),
        "rail_walk_riders":  round(float(r["rail_walk_riders"]),  1),
        "rail_bike_riders":  round(float(r["rail_bike_riders"]),  1),
        "rail_drive_riders": round(float(r["rail_drive_riders"]), 1),
        "drive_riders":      round(float(r["drive_riders"]),      1),
        "walk_riders":       round(float(r["walk_riders"]),       1),
        "bike_riders":       round(float(r["bike_riders"]),       1),
        "local_riders":      round(float(r["local_riders"]),      1),
        "total_jobs":        int(r["total_jobs"]),
    })

# ── 6. Tract-level totals for choropleth ──────────────────────────────────────

con3 = duckdb.connect()
tract_map = con3.execute("""
    SELECT tabblk2020, trct
    FROM read_csv_auto('mi_xwalk.csv.gz', all_varchar=true)
    WHERE CAST(blklatdd AS DOUBLE) BETWEEN 42.06 AND 42.86
      AND CAST(blklondd AS DOUBLE) BETWEEN -84.03 AND -82.78
""").df()
con3.close()

logit["h_trct"] = logit["h_geocode"].map(tract_map.set_index("tabblk2020")["trct"].to_dict())

tract_agg = (
    logit.dropna(subset=["h_trct"])
    .groupby("h_trct")
    .agg(
        rail_walk =("rail_walk_riders",  "sum"),
        rail_bike =("rail_bike_riders",  "sum"),
        rail_drive=("rail_drive_riders", "sum"),
        drive     =("drive_riders",      "sum"),
        walk      =("walk_riders",       "sum"),
        bike      =("bike_riders",       "sum"),
        local     =("local_riders",      "sum"),
    )
    .reset_index()
)

# Dominant h_station per tract (rider-weighted)
tract_station = (
    logit.dropna(subset=["h_trct"])
    .groupby(["h_trct", "h_station"])["riders"].sum()
    .reset_index().sort_values("riders", ascending=False)
    .drop_duplicates("h_trct")
    .set_index("h_trct")["h_station"]
)

tract_zones = {
    row["h_trct"]: {
        "h_station":  tract_station.get(row["h_trct"], None),
        "rail_walk":  round(float(row["rail_walk"]),  1),
        "rail_bike":  round(float(row["rail_bike"]),  1),
        "rail_drive": round(float(row["rail_drive"]), 1),
        "drive":      round(float(row["drive"]),      1),
        "walk":       round(float(row["walk"]),        1),
        "bike":       round(float(row["bike"]),        1),
        "local":      round(float(row["local"]),      1),
    }
    for _, row in tract_agg.iterrows()
}

print(f"Tract zones for choropleth: {len(tract_zones)}")

stations = [
    {"name": "Ann Arbor",         "lat": 42.2858, "lon": -83.7312},
    {"name": "Dearborn",          "lat": 42.3140, "lon": -83.1827},
    {"name": "Detroit (New Ctr)", "lat": 42.3679, "lon": -83.0726},
    {"name": "Royal Oak",         "lat": 42.4890, "lon": -83.1480},
    {"name": "Troy",              "lat": 42.5560, "lon": -83.2053},
    {"name": "Pontiac",           "lat": 42.6381, "lon": -83.2958},
]

output = {
    "meta": {
        "threshold_rail_riders": THRESHOLD,
        "n_flows": len(flows),
        "total_rail_riders": round(float(pairs["rail_riders"].sum()), 1),
        "skipped_missing_centroid": skipped,
    },
    "flows":       flows,
    "stations":    stations,
    "tract_zones": tract_zones,
}

with open("transit_flows.json", "w") as f:
    json.dump(output, f, indent=2)

print(f"Exported {len(flows)} flows  ({skipped} skipped — missing centroid)")
print(f"Total rail riders in export: {pairs['rail_riders'].sum():,.1f}")
print(f"Written to: transit_flows.json")
print(f"\nUpload to your site's public/Transit/ directory:")
print(f"  transit_flows.json")
print(f"  detroit_council_districts.geojson")
