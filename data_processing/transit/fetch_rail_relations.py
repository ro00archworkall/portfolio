"""
fetch_rail_relations.py — per-relation spatial filtering
Each relation gets its own keep/role rules to avoid centroid bleed-through.
"""

import json, urllib.request, urllib.parse, time

DROP_E = -82.95   # east hard-drop (Shore Line lake-shore tail)

# (clat, clon, min_lat, min_lon, max_lat, max_lon) → (keep, role)
# role: 'main' | 'extended' | None (drop)
RELATIONS = [
    {
        "id": 9838166, "name": "Michigan Subdivision (Amtrak)",
        "filter": lambda clat, clon, mnlat, mnlon, mxlat, mxlon: (
            # Drop only the lake-shore east tail; include the full AA–Dearborn segment
            (False, None) if clon > DROP_E
            # West tail past AA station → faded (threshold at -83.73, at AA lon)
            else ('extended' if clon < -83.73 else 'main', True)[::-1]
        ),
    },
    {
        "id": 9838519, "name": "Michigan Line (Conrail)",
        "filter": lambda clat, clon, mnlat, mnlon, mxlat, mxlon: (
            # Trim to where Conrail meets Shore Line start (~-83.106);
            # -83.105 keeps features down to centroid -83.1066 whose east coord -83.1058
            # nearly touches the Shore Line west start at -83.1057
            (True, 'main') if (42.27 < clat < 42.40 and -83.25 < clon < -83.105)
            else (False, None)
        ),
    },
    {
        "id": 14696200, "name": "Shore Line Subdivision (CN)",
        "filter": lambda clat, clon, mnlat, mnlon, mxlat, mxlon: (
            # Drop south spur and oval by raising centroid threshold to 42.315;
            # Dearborn junction connector is handled by the Conrail relation.
            (False, None) if mnlat < 42.27 or clat < 42.315 or clon > DROP_E
            else (True, 'main')
        ),
    },
    {
        "id": 9716790, "name": "Holly Subdivision (CN)",
        "filter": lambda clat, clon, mnlat, mnlon, mxlat, mxlon: (
            # Drop anything centered south of New Center
            (False, None) if clat < 42.35
            # North of Pontiac → faded tail
            else (True, 'extended' if clat > 42.645 else 'main')
        ),
    },
]

def fetch_overpass(query):
    url  = "https://overpass-api.de/api/interpreter"
    data = urllib.parse.urlencode({"data": query}).encode()
    req  = urllib.request.Request(url, data=data, method="POST")
    req.add_header("User-Agent", "transit-model/1.0")
    with urllib.request.urlopen(req, timeout=90) as r:
        return json.loads(r.read())

all_features = []

for rel in RELATIONS:
    query = f"""
[out:json][timeout:60];
relation({rel['id']});
way(r);
out geom;
"""
    print(f"Fetching {rel['name']} ({rel['id']}) …")
    t0  = time.time()
    osm = fetch_overpass(query)
    els = osm.get("elements", [])
    kept = dropped = 0
    time.sleep(1)

    for el in els:
        if el["type"] != "way" or "geometry" not in el:
            continue
        coords = [[pt["lon"], pt["lat"]] for pt in el["geometry"]]
        if len(coords) < 2:
            continue

        lats = [c[1] for c in coords]
        lons = [c[0] for c in coords]
        clat  = sum(lats) / len(lats)
        clon  = sum(lons) / len(lons)
        mnlat, mxlat = min(lats), max(lats)
        mnlon, mxlon = min(lons), max(lons)

        keep, role = rel["filter"](clat, clon, mnlat, mnlon, mxlat, mxlon)
        if not keep:
            dropped += 1
            continue

        all_features.append({
            "type": "Feature",
            "properties": {"relation": rel["name"], "role": role},
            "geometry": {"type": "LineString", "coordinates": coords},
        })
        kept += 1

    print(f"  {len(els)} ways → {kept} kept, {dropped} dropped  ({time.time()-t0:.1f}s)")

# ── Seam bridge: snap Conrail east end to Shore Line west end ─────────────────
def _east_pt(feats, rel):
    """Return the easternmost [lon, lat] coordinate across all features for rel."""
    candidates = [c for f in feats if rel in f["properties"]["relation"]
                  for c in f["geometry"]["coordinates"]]
    return max(candidates, key=lambda c: c[0])

def _west_pt(feats, rel):
    """Return the westernmost [lon, lat] coordinate across all features for rel."""
    candidates = [c for f in feats if rel in f["properties"]["relation"]
                  for c in f["geometry"]["coordinates"]]
    return min(candidates, key=lambda c: c[0])

cr_end  = _east_pt(all_features, "Conrail")
sl_start = _west_pt(all_features, "Shore Line")
gap_m = abs(cr_end[0] - sl_start[0]) * 85_000
if gap_m < 500:
    all_features.append({
        "type": "Feature",
        "properties": {"relation": "Seam bridge", "role": "main"},
        "geometry": {"type": "LineString", "coordinates": [cr_end, sl_start]},
    })
    print(f"Seam bridge added ({gap_m:.0f}m): {cr_end} → {sl_start}")

# ── Holly Sub northwest tail extension ────────────────────────────────────────
# Extrapolate the line's own direction past the viewport edge
holly_ext_pts = sorted(
    [c for f in all_features
       if "Holly" in f["properties"]["relation"]
       and f["properties"]["role"] == "extended"
     for c in f["geometry"]["coordinates"]],
    key=lambda c: c[1], reverse=True   # northernmost first
)
if len(holly_ext_pts) >= 10:
    tip  = holly_ext_pts[0]
    anch = holly_ext_pts[9]
    dlat = tip[1] - anch[1]
    dlon = tip[0] - anch[0]
    if dlat > 0:
        t   = 2.0 / dlat              # scale so delta_lat = 2.0°
        ext = [tip[0] + dlon * t, tip[1] + 2.0]
        all_features.append({
            "type": "Feature",
            "properties": {"relation": "Holly tail ext", "role": "extended"},
            "geometry": {"type": "LineString", "coordinates": [tip, ext]},
        })
        print(f"Holly tail extended: {tip} → {ext}")

main_n = sum(1 for f in all_features if f["properties"]["role"] == "main")
ext_n  = sum(1 for f in all_features if f["properties"]["role"] == "extended")
print(f"\nTotal: {len(all_features)} features  ({main_n} main  {ext_n} extended)")

geo = {"type": "FeatureCollection", "features": all_features}

# Written straight into the website's data folder (run this script from data_processing/transit/).
OUTPUTS = [
    "../../website/public/projects/transit/rail_corridor.geojson",
]
for path in OUTPUTS:
    with open(path, "w") as f:
        json.dump(geo, f)
    print(f"Written: {path}")
