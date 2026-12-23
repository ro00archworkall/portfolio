# One-time data prep: water areas from OpenStreetMap (both sides of the border; the US Census layer stops
# at it). Joins each relation's shoreline segments into closed shapes, islands as holes.
# usage: python3 -I osm_water.py <overpass json> [<overpass json> ...] <out.geojson>
# The Overpass queries used (2026-10-17), bbox south,west,north,east:
#   relation["natural"="water"]["name"~"Lake Saint Clair"](42.15,-83.35,42.55,-82.60); out geom;
#   relation["water"="river"](42.24,-83.25,42.36,-82.92); out geom;      (Detroit River, Rouge River)
import json, sys
from shapely.geometry import LineString, mapping
from shapely.ops import polygonize, unary_union

*inputs, out = sys.argv[1:]
features = []
for path in inputs:
    for rel in json.load(open(path))["elements"]:
        if rel["type"] != "relation": continue
        lines = {"outer": [], "inner": []}
        for m in rel.get("members", []):
            if m.get("type") == "way" and m.get("geometry") and m.get("role") in lines:
                lines[m["role"]].append(LineString([(p["lon"], p["lat"]) for p in m["geometry"]]))
        outer = unary_union(list(polygonize(unary_union(lines["outer"])))) if lines["outer"] else None
        if outer is None or outer.is_empty: continue
        if lines["inner"]:
            inner = unary_union(list(polygonize(unary_union(lines["inner"]))))
            outer = outer.difference(inner)
        name = rel.get("tags", {}).get("name") or "Detroit River"
        features.append({"type": "Feature", "properties": {"name": name}, "geometry": mapping(outer.simplify(0.00002))})
        print(f"{name}: area {outer.area:.5f} deg^2")
json.dump({"type": "FeatureCollection", "features": features}, open(out, "w"))
