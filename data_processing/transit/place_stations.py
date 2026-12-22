"""
place_stations.py

Fetches NARN segment geometries for the Wolverine corridor (Ann Arbor → Detroit → Pontiac),
builds an ordered corridor LineString clipped to our portal-to-portal range, projects
station points onto it, and writes station_mileposts.csv.
"""

import requests
import geopandas as gpd
import pandas as pd
from shapely.geometry import Point, LineString
from shapely.ops import linemerge, unary_union, nearest_points

NARN_URL = (
    "https://services.arcgis.com/xOi1kZaI0eWDREZv/arcgis/rest/services"
    "/NTAD_North_American_Rail_Network_Lines/FeatureServer/0/query"
)

UTM17N = "EPSG:32617"   # metres; accurate for Michigan
WGS84  = "EPSG:4326"

# Ann Arbor and Pontiac as anchor points for clipping (WGS84)
ANN_ARBOR_PT = Point(-83.7312, 42.2792)
PONTIAC_PT   = Point(-83.2908, 42.6381)

# Wolverine corridor stations (WGS84)
STATIONS = {
    "Ann Arbor":         Point(-83.7312, 42.2792),
    "Dearborn":          Point(-83.1827, 42.3229),
    "Detroit (New Ctr)": Point(-83.0726, 42.3679),
    "Pontiac":           Point(-83.2908, 42.6381),
}


def fetch_geojson(where, fields="OBJECTID,RROWNER1,SUBDIV,TRACKS,PASSNGR,MILES"):
    r = requests.get(NARN_URL, params={
        "outFields": fields,
        "where": where,
        "f": "geojson",
        "resultRecordCount": 300,
    }, timeout=30)
    r.raise_for_status()
    return gpd.read_file(r.text).to_crs(UTM17N)


def clip_to_corridor(gdf, west_pt_wgs84, east_pt_wgs84, buffer_m=200):
    """
    Keep only segments whose centroid falls between the x-coordinates of
    the two anchor points (plus a small buffer).
    """
    west = gpd.GeoSeries([west_pt_wgs84], crs=WGS84).to_crs(UTM17N).iloc[0]
    east = gpd.GeoSeries([east_pt_wgs84], crs=WGS84).to_crs(UTM17N).iloc[0]
    x_min = min(west.x, east.x) - buffer_m
    x_max = max(west.x, east.x) + buffer_m
    centroids = gdf.geometry.centroid
    mask = (centroids.x >= x_min) & (centroids.x <= x_max)
    return gdf[mask].copy()


def order_and_chain(gdf, sort_axis, ascending=True):
    """
    Sort segments by centroid on `sort_axis` ('x' or 'y'), merge into
    a single LineString, then ensure the line runs in the expected direction.
    ascending=True  → line should increase along sort_axis (west→east or south→north)
    Returns (LineString_in_UTM17N, ordered_GeoDataFrame).
    """
    gdf = gdf.copy()
    centroids = gdf.geometry.centroid
    gdf["_sort"] = centroids.x if sort_axis == "x" else centroids.y
    gdf = gdf.sort_values("_sort", ascending=ascending).reset_index(drop=True)

    merged = linemerge(unary_union(gdf.geometry))

    if isinstance(merged, LineString):
        line = merged
    else:
        idx = 0 if sort_axis == "x" else 1
        parts = sorted(merged.geoms, key=lambda g: g.coords[0][idx],
                       reverse=not ascending)
        coords = []
        for part in parts:
            coords.extend(part.coords)
        line = LineString(coords)

    # Ensure direction: first coord should be <= last coord on sort_axis
    coord_idx = 0 if sort_axis == "x" else 1
    first_val = line.coords[0][coord_idx]
    last_val  = line.coords[-1][coord_idx]
    if ascending and first_val > last_val:
        line = LineString(list(line.coords)[::-1])
        print(f"    reversed line so it runs in ascending {sort_axis} direction")
    elif not ascending and first_val < last_val:
        line = LineString(list(line.coords)[::-1])
        print(f"    reversed line so it runs in descending {sort_axis} direction")

    return line, gdf


def project_stations(corridor_line_m, stations_wgs84):
    """
    For each station, project onto corridor_line_m (UTM metres).
    Returns a list of dicts with distance info.
    """
    stations_gdf = gpd.GeoSeries(
        [v for v in stations_wgs84.values()],
        index=list(stations_wgs84.keys()),
        crs=WGS84
    ).to_crs(UTM17N)

    results = []
    for name, pt in stations_gdf.items():
        dist_m  = corridor_line_m.project(pt)
        nearest = corridor_line_m.interpolate(dist_m)
        snap_m  = pt.distance(nearest)
        results.append({
            "station":          name,
            "dist_from_start_m": round(dist_m, 1),
            "dist_from_start_mi": round(dist_m / 1609.34, 2),
            "snap_dist_m":       round(snap_m, 1),
        })
    return results


def main():
    print("\n── Fetching NARN segments ──")
    ml_ns  = fetch_geojson("SUBDIV='MICHIGAN LINE (NS)' AND STATEAB='MI'")
    csao   = fetch_geojson("SUBDIV='MICHIGAN LINE (CSAO)' AND STATEAB='MI'")
    holly  = fetch_geojson("SUBDIV='HOLLY' AND STATEAB='MI' AND PASSNGR='A'")

    print(f"  ML (NS) raw:   {len(ml_ns)} segs, {ml_ns['MILES'].sum():.1f} mi")
    print(f"  ML (CSAO) raw: {len(csao)} segs, {csao['MILES'].sum():.1f} mi")
    print(f"  Holly raw:     {len(holly)} segs, {holly['MILES'].sum():.1f} mi")

    # ── Clip Michigan Line to Ann Arbor → Detroit (drop the Chicago tail) ──
    # Ann Arbor is the western anchor; Detroit New Ctr is the eastern anchor
    detroit_pt = Point(-83.0726, 42.3679)
    ml_ns_clip  = clip_to_corridor(ml_ns,  ANN_ARBOR_PT, detroit_pt)
    csao_clip   = clip_to_corridor(csao,   ANN_ARBOR_PT, detroit_pt)
    ml_all_clip = pd.concat([ml_ns_clip, csao_clip], ignore_index=True)

    print(f"\n  ML clipped:    {len(ml_all_clip)} segs, "
          f"{ml_all_clip['MILES'].sum():.1f} mi  (Ann Arbor → Detroit)")
    print(f"  Holly:         {len(holly)} segs, {holly['MILES'].sum():.1f} mi  "
          f"(Detroit → Pontiac)")

    # ── Build ordered sub-lines ──────────────────────────────────────────────
    print("\n── Building corridor line ──")

    # ML: west→east = ascending x
    # Holly: south→north = ascending y (Detroit at low y, Pontiac at high y)
    ml_line, ml_ordered  = order_and_chain(ml_all_clip, sort_axis="x", ascending=True)
    holly_line, _        = order_and_chain(holly,       sort_axis="y", ascending=True)

    ml_km    = ml_line.length / 1000
    holly_km = holly_line.length / 1000
    print(f"  Michigan Line segment: {ml_km:.2f} km / {ml_km*0.621:.2f} mi")
    print(f"  Holly Sub segment:     {holly_km:.2f} km / {holly_km*0.621:.2f} mi")

    # ── Project stations onto each sub-line, report raw distances ───────────
    print("\n── Raw projections (from western end of each sub-line) ──")
    ml_results    = project_stations(ml_line,    STATIONS)
    holly_results = project_stations(holly_line, STATIONS)

    print(f"\n{'Station':<22} {'ML dist (mi)':>13} {'Holly dist (mi)':>16} "
          f"{'ML snap (m)':>12} {'Holly snap (m)':>15}")
    print("─" * 82)
    for ml, hl in zip(ml_results, holly_results):
        print(f"{ml['station']:<22} {ml['dist_from_start_mi']:>13.2f} "
              f"{hl['dist_from_start_mi']:>16.2f} "
              f"{ml['snap_dist_m']:>12.1f} {hl['snap_dist_m']:>15.1f}")

    # ── Compute MP from Ann Arbor ────────────────────────────────────────────
    # Ann Arbor is on the ML line; Pontiac is on the Holly line.
    # Detroit (New Ctr) is the junction — use the Holly line for it and Pontiac;
    # use the ML line for Ann Arbor and Dearborn.
    aa_dist_m  = next(r["dist_from_start_m"] for r in ml_results
                      if r["station"] == "Ann Arbor")

    print(f"\n  Ann Arbor sits at {aa_dist_m/1609.34:.2f} mi from the western "
          f"ML geometry end — zeroing from here.")

    # For the Holly sub-line, zero from Detroit New Ctr
    det_holly_m = next(r["dist_from_start_m"] for r in holly_results
                       if r["station"] == "Detroit (New Ctr)")

    print(f"  Detroit (New Ctr) sits at {det_holly_m/1609.34:.2f} mi from "
          f"the southern Holly geometry end — zeroing Holly from here.")

    # ML from Ann Arbor to its eastern end (CSAO/Detroit terminal entry)
    ml_total_m     = ml_line.length
    ml_aa_to_end_m = ml_total_m - aa_dist_m

    # DETROIT TERMINAL GAP: NARN ML ends at the CSAO connector;
    # Holly starts at Detroit New Center.  The connector is ~2.4 mi estimated
    # (segment 12 in corridor_track_segments.csv).
    terminal_gap_m = 2.39 * 1609.34

    # The combined offset to place the Holly sub-line origin:
    holly_origin_from_aa_m = ml_aa_to_end_m + terminal_gap_m

    print(f"\n  ML from Ann Arbor to end:  {ml_aa_to_end_m/1609.34:.2f} mi")
    print(f"  Detroit terminal gap:       2.39 mi (estimated segment 12)")
    print(f"  Holly origin from AA:      {holly_origin_from_aa_m/1609.34:.2f} mi")

    print("\n── Station mileposts from Ann Arbor ──")
    print(f"\n{'Station':<22} {'MP from AA (mi)':>16} {'Snap dist (m)':>14} {'Source line':>12}")
    print("─" * 68)

    final = []
    for r in ml_results:
        if r["station"] in ("Ann Arbor", "Dearborn"):
            mp_mi = (r["dist_from_start_m"] - aa_dist_m) / 1609.34
            snap  = r["snap_dist_m"]
            src   = "ML"
            print(f"{r['station']:<22} {mp_mi:>16.2f} {snap:>14.1f} {src:>12}")
            final.append({"station": r["station"], "mp_from_aa_mi": round(mp_mi, 2),
                          "snap_dist_m": snap, "source_line": src})

    for r in holly_results:
        if r["station"] in ("Detroit (New Ctr)", "Pontiac"):
            # Holly distances are measured from Detroit (south end) after direction fix
            mp_mi = (r["dist_from_start_m"] / 1609.34) + holly_origin_from_aa_m / 1609.34
            snap  = r["snap_dist_m"]
            src   = "Holly"
            print(f"{r['station']:<22} {mp_mi:>16.2f} {snap:>14.1f} {src:>12}")
            final.append({"station": r["station"], "mp_from_aa_mi": round(mp_mi, 2),
                          "snap_dist_m": snap, "source_line": src})

    pd.DataFrame(final).to_csv("station_mileposts.csv", index=False)
    print("\n  Written to station_mileposts.csv")
    print("\n  ⚠  Snap distance > 200 m means the station coordinate sits off the")
    print("  NARN centreline — expected for urban stations near yards/switches.")
    print("  Values under ~500 m are reliable for corridor modelling purposes.")


if __name__ == "__main__":
    main()
