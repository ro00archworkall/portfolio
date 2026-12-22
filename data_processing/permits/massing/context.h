#pragma once
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "geometry.h"
#include "parcel.h"

// Site context (test): real surroundings from city data, drawn around the permitted building.
//  - neighbor buildings: Detroit_Building_Footprints_(Public_Safety), 2020, with MEDIAN_HGT
//  - ground surfaces:    DWSD_Impervious_Surfaces_2025 (layer 155): road, sidewalk, driveway, ...

inline double CONTEXT_MARGIN = 50.0;    // feet of surroundings shown beyond the lot (--margin=N)

// One flat ground shape from the impervious layer: its category and outline (lon/lat until converted).
struct Surface { std::string category; Polygon outline; std::vector<Polygon> holes; };   // holes: inner rings (e.g. city blocks inside a road)

// Download everything of one layer inside a lon/lat box into `path` (once; reruns reuse the file).
inline void fetchBox(const std::string& layerUrl, const std::string& path, const std::string& fields,
                     double west, double south, double east, double north) {
    if (std::filesystem::exists(path)) return;
    std::ostringstream box;
    box.precision(12);
    box << west << "," << south << "," << east << "," << north;
    std::system(("curl -s -o '" + path + "' '" + layerUrl + "/query' --data 'geometry=" + box.str() +
                 "&geometryType=esriGeometryEnvelope&inSR=4326&outSR=4326&spatialRel=esriSpatialRelIntersects"
                 "&outFields=" + fields + "&resultRecordCount=2000&f=json'").c_str());
}

// Download neighbor buildings and ground surfaces around a lot: its lon/lat box grown by about
// 150 ft, enough for any margin up to 100 ft (1 ft = 1/364000 degree of latitude). `drawnLonLat`
// (optional) is everything drawn on the site (an assembled site's parcels in use, the building): if
// it reaches more than 100 ft past the lot (farther than the usual box covers with the drawing's 50 ft
// margin), the box grows to 150 ft past it instead. A grown box is noted in
// data/<id>_ctx.box; the three files are downloaded again whenever the box they hold is too small.
inline void fetchContext(const std::string& id, const Polygon& lotLonLat, const Polygon& drawnLonLat = {}) {
    if (!safeId(id)) return;
    double west = 1e9, south = 1e9, east = -1e9, north = -1e9;
    for (Point2 p : lotLonLat) {
        west = std::min(west, p.x); east = std::max(east, p.x);
        south = std::min(south, p.y); north = std::max(north, p.y);
    }
    double dLat = 150 / 364000.0, dLon = dLat / std::cos(south * PI / 180);
    double lotBox[4] = {west, south, east, north};
    for (Point2 p : drawnLonLat) {
        west = std::min(west, p.x); east = std::max(east, p.x);
        south = std::min(south, p.y); north = std::max(north, p.y);
    }
    double reachLat = 100 / 364000.0, reachLon = reachLat / std::cos(lotBox[1] * PI / 180);
    bool grown = west < lotBox[0] - reachLon || south < lotBox[1] - reachLat ||
                 east > lotBox[2] + reachLon || north > lotBox[3] + reachLat;
    if (!grown) { west = lotBox[0]; south = lotBox[1]; east = lotBox[2]; north = lotBox[3]; }   // the usual box
    if (grown) {   // download again unless the files already cover this bigger box
        std::string boxPath = "data/" + id + "_ctx.box";
        double held[4];
        std::ifstream had(boxPath);
        bool covered = (had >> held[0] >> held[1] >> held[2] >> held[3]) &&
                       held[0] <= west && held[1] <= south && held[2] >= east && held[3] >= north;
        if (!covered) {
            for (const char* layer : {"_ctx_buildings.json", "_ctx_surfaces.json", "_ctx_streets.json"})
                std::filesystem::remove("data/" + id + layer);
            std::ofstream box(boxPath);
            box.precision(12);
            box << west << " " << south << " " << east << " " << north << "\n";
        }
    }
    std::string base = "https://services2.arcgis.com/qvkbeam7Wirps6zC/ArcGIS/rest/services/";
    fetchBox(base + "Detroit_Building_Footprints_(Public_Safety)/FeatureServer/0", "data/" + id + "_ctx_buildings.json",
             "bldgType,STORIES,MEDIAN_HGT", west - dLon, south - dLat, east + dLon, north + dLat);
    fetchBox(base + "DWSD_Impervious_Surfaces_2025/FeatureServer/155", "data/" + id + "_ctx_surfaces.json",
             "CateTitle", west - dLon, south - dLat, east + dLon, north + dLat);
    fetchBox(base + "Detroit_Street_Centerline/FeatureServer/0", "data/" + id + "_ctx_streets.json",
             "STREETPREF,STREETNAME,STREETTYPE", west - dLon, south - dLat, east + dLon, north + dLat);
}

// Every building in the downloaded box (outline lon/lat, height in feet: MEDIAN_HGT, else 12 per story).
inline std::vector<Building> readContextBuildings(const std::string& id) {
    std::ifstream in("data/" + id + "_ctx_buildings.json");
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    std::vector<Building> out;
    if (j.is_discarded() || !j.contains("features")) return out;
    for (auto& f : j["features"]) {
        if (f["geometry"].is_null() || !f["geometry"].contains("rings")) continue;
        auto& a = f["attributes"];
        Building b;
        for (auto& c : f["geometry"]["rings"][0]) b.outline.push_back({c[0].get<double>(), c[1].get<double>()});
        if (b.outline.size() > 1) b.outline.pop_back();
        b.accessory = a["bldgType"].is_string() && a["bldgType"].get<std::string>() == "Accessory";
        b.stories = a["STORIES"].is_number() ? a["STORIES"].get<double>() : 1;
        b.heightFt = a["MEDIAN_HGT"].is_number() && a["MEDIAN_HGT"].get<double>() > 0 ? a["MEDIAN_HGT"].get<double>()
                                                                                       : 12 * std::max(b.stories, 1.0);
        if (b.outline.size() >= 3) out.push_back(b);
    }
    return out;
}

// One record's rings -> shapes. In this Esri format outer rings run clockwise and holes
// counterclockwise (roads are one big shape with the city blocks as holes). Each hole is kept with
// the smallest outer ring of the same record that contains it, so a shape and its holes stay one
// thing: drawn as one shape (no seams) and asked "is this point on it?" as one.
inline void addRings(const nlohmann::json& rings, const std::string& category, std::vector<Surface>& out) {
    std::vector<Surface> outers;   // this record's outer rings
    std::vector<Polygon> holes;    // this record's holes, matched to an outer ring below
    for (auto& ring : rings) {
        Polygon pts;
        for (auto& c : ring) pts.push_back({c[0].get<double>(), c[1].get<double>()});
        if (pts.size() > 1) pts.pop_back();
        if (pts.size() < 3) continue;
        if (signedArea(pts) < 0) outers.push_back({category, pts, {}});   // clockwise = outer ring
        else holes.push_back(pts);
    }
    for (auto& h : holes) {
        Surface* owner = nullptr;
        for (auto& o : outers)
            if (insidePolygon(h[0], o.outline) && (!owner || area(o.outline) < area(owner->outline))) owner = &o;
        if (owner) owner->holes.push_back(h);
    }
    out.insert(out.end(), outers.begin(), outers.end());
}

// Every ground surface in the downloaded box, except building roofs (the buildings come from the
// footprint layer instead), each with its holes (see addRings).
inline std::vector<Surface> readSurfaces(const std::string& id) {
    std::ifstream in("data/" + id + "_ctx_surfaces.json");
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    std::vector<Surface> out;
    if (j.is_discarded() || !j.contains("features")) return out;
    for (auto& f : j["features"]) {
        if (f["geometry"].is_null() || !f["geometry"].contains("rings")) continue;
        std::string category = f["attributes"]["CateTitle"].is_string() ? f["attributes"]["CateTitle"].get<std::string>() : "";
        if (category == "main_building" || category == "damaged_building") continue;
        addRings(f["geometry"]["rings"], category, out);
    }
    // draw order: roads, then everything else on top
    auto rank = [](const Surface& s) {
        return s.category == "road" || s.category == "unpaved_road" || s.category == "bridge" ? 0 : 1;
    };
    std::stable_sort(out.begin(), out.end(), [&](const Surface& a, const Surface& b) { return rank(a) < rank(b); });
    return out;
}

// Ground fill for each surface category: roads darkest, then parking and driveways, then walks.
inline std::string surfaceStyle(const std::string& category) {
    if (category == "road" || category == "unpaved_road" || category == "bridge") return "fill='#D3D2DA' stroke='none'";
    if (category.find("parking") != std::string::npos) return "fill='#DEDDE4' stroke='none'";
    if (category.find("driveway") != std::string::npos || category == "paved_surface" || category == "gravel_pavement")
        return "fill='#E4E3E9' stroke='none'";
    return "fill='#ECEBF0' stroke='none'";   // sidewalks, medians, decks
}

// Ground questions shared by trees, centerlines and sidewalk joints. `surfaces` are in feet and
// NOT cut to the drawing window, so measurements near the window's edge are still right.
inline bool isRoadCategory(const std::string& c) { return c == "road" || c == "unpaved_road"; }

// Is p inside this shape: inside its outline and not inside one of its own holes?
inline bool insideSurface(Point2 p, const Surface& s) {
    if (!insidePolygon(p, s.outline)) return false;
    for (auto& h : s.holes) if (insidePolygon(p, h)) return false;
    return true;
}

// Is p on a road? Inside some road shape, not counting that road's own holes (the blocks). A road
// lying inside another road's hole (an alley, a service street) is still road.
inline bool onRoad(const std::vector<Surface>& surfaces, Point2 p) {
    for (auto& s : surfaces)
        if (isRoadCategory(s.category) && insideSurface(p, s)) return true;
    return false;
}

// Is p on a driveway, parking lot or other paved surface (roads aside)?
inline bool onPavedNotRoad(const std::vector<Surface>& surfaces, Point2 p) {
    for (auto& s : surfaces) {
        const std::string& c = s.category;
        bool paved = c.find("driveway") != std::string::npos || c.find("parking") != std::string::npos || c == "paved_surface";
        if (paved && insidePolygon(p, s.outline)) return true;
    }
    return false;
}

// How far out from p (along unit direction `dir`) the road starts, checking 3 to 20 ft; 0 if not.
inline double roadDistance(const std::vector<Surface>& surfaces, Point2 p, Point2 dir) {
    for (double d : {3.0, 8.0, 12.0, 16.0, 20.0})
        if (onRoad(surfaces, {p.x + dir.x * d, p.y + dir.y * d})) return d;
    return 0;
}

// A repeatable "random" number in [0, 1) from a spot's coordinates: the same spot always gives the
// same number, so trees don't jump around between runs.
inline double spotRandom(double x, double y, int salt) {
    unsigned long h = (unsigned long)(long)std::lround(x * 10) * 73856093UL ^ (unsigned long)(long)std::lround(y * 10) * 19349663UL ^
                      (unsigned long)salt * 83492791UL;
    h ^= h >> 13; h *= 0x5bd1e995UL; h ^= h >> 15;
    return (h % 10000) / 10000.0;
}

// A street tree spot and its size (varied a little, so streets don't look stamped).
struct TreeSpot { Point2 p; double radius, top; };

// Street trees (illustrative; the city's tree inventory covers only ~3,000 trees citywide).
// Walk each sidewalk's outline and put trees in the grass strip between the walk and the road,
// 22-38 ft apart with about 1 in 5 spots left empty and sizes varied (repeatable per location).
// Skipped on driveways, parking or roads, within 6 ft of a building, and within 18 ft of another
// tree. Surfaces and buildings in feet.
inline std::vector<TreeSpot> streetTreeSpots(const std::vector<Surface>& surfaces, const std::vector<Polygon>& buildings) {
    auto nearBuilding = [&](Point2 p) {
        for (auto& b : buildings) {
            if (insidePolygon(p, b)) return true;
            for (size_t k = 0; k < b.size(); k++)
                if (pointSegmentDistance(p, b[k], b[(k + 1) % b.size()]) < 6) return true;
        }
        return false;
    };
    std::vector<TreeSpot> spots;
    auto tooClose = [&](Point2 p) {
        for (auto& q : spots) if (std::hypot(p.x - q.p.x, p.y - q.p.y) < 18) return true;
        return false;
    };
    for (auto& s : surfaces) {
        if (s.category != "paved_sidewalk") continue;
        // Walk the sidewalk's outline (strips wind around corners, so follow their edges): at
        // varied gaps, look out from each side for road; if found within 8-20 ft, the tree goes
        // halfway between the walk and the road (the grass strip).
        double carry = 15;   // distance left until the next sample
        size_t n = s.outline.size();
        for (size_t i = 0; i < n; i++) {
            Point2 a = s.outline[i], b = s.outline[(i + 1) % n];
            double len = std::hypot(b.x - a.x, b.y - a.y);
            if (len < 1e-6) continue;
            Point2 dir = {(b.x - a.x) / len, (b.y - a.y) / len};
            double t = carry;
            for (; t <= len; t += 22 + 16 * spotRandom(a.x + t, a.y, 1)) {   // gaps of 22-38 ft
                Point2 p0 = {a.x + dir.x * t, a.y + dir.y * t};
                if (spotRandom(p0.x, p0.y, 2) < 0.2) continue;   // about 1 in 5 spots stays empty
                for (double side : {-1.0, 1.0}) {
                    Point2 out = {-dir.y * side, dir.x * side};
                    double roadAt = roadDistance(surfaces, p0, out);
                    if (roadAt < 8) continue;   // no grass strip on this side
                    double mid = roadAt / 2 + 1;   // halfway between walk and road
                    Point2 p = {p0.x + out.x * mid, p0.y + out.y * mid};
                    if (insidePolygon(p, s.outline) || onRoad(surfaces, p) || onPavedNotRoad(surfaces, p) ||
                        nearBuilding(p) || tooClose(p)) continue;
                    double size = spotRandom(p.x, p.y, 3);   // canopy 12-20 ft across, 20-30 ft tall
                    spots.push_back({p, 6 + 4 * size, 20 + 10 * size});
                }
            }
            carry = t - len;   // the next gap continues onto the next edge
        }
    }
    return spots;
}

// Sidewalk joints (the lines between slabs), very low detail: every 10 ft along each road-facing
// edge of a walk, a line straight across the walk to its other edge (at most 8 ft; longer ones
// ran along the walk at a bend and are dropped). Only inside the window.
inline std::vector<Ground> sidewalkJoints(const std::vector<Surface>& surfaces, const Polygon& window) {
    const std::string style = "fill='none' stroke='#D6D5E0' stroke-width='0.7'";
    std::vector<Ground> joints;
    for (auto& s : surfaces) {
        if (s.category != "paved_sidewalk") continue;
        double carry = 5;
        size_t n = s.outline.size();
        for (size_t i = 0; i < n; i++) {
            Point2 a = s.outline[i], b = s.outline[(i + 1) % n];
            double len = std::hypot(b.x - a.x, b.y - a.y);
            if (len < 1e-6) continue;
            Point2 dir = {(b.x - a.x) / len, (b.y - a.y) / len};
            double t = carry;
            for (; t <= len; t += 10) {
                Point2 p0 = {a.x + dir.x * t, a.y + dir.y * t};
                for (double side : {-1.0, 1.0}) {
                    Point2 out = {-dir.y * side, dir.x * side}, in = {-out.x, -out.y};
                    if (!roadDistance(surfaces, p0, out)) continue;   // only edges that face a road
                    double d = 0.5;   // walk across until leaving the sidewalk (at most 15 ft)
                    while (d < 9 && insidePolygon({p0.x + in.x * (d + 0.5), p0.y + in.y * (d + 0.5)}, s.outline)) d += 0.5;
                    Point2 p1 = {p0.x + in.x * d, p0.y + in.y * d};
                    // a joint must end across the walk within 8 ft (walks are ~5-6 ft); longer means it
                    // ran along the walk at a corner or bend, so drop it
                    if (d < 2.5 || d > 8 || !insidePolygon(p0, window) || !insidePolygon(p1, window)) continue;
                    joints.push_back({style, {p0, p1}, 1, ""});
                }
            }
            carry = t - len;
        }
    }
    return joints;
}

// A street tree as a prism: an 8-sided canopy `radius` ft across its half-width, from 10 ft up to `top`.
inline Prism treePrism(const TreeSpot& s, char style) {
    Prism t;
    Point2 c = s.p;
    for (int k = 0; k < 8; k++)
        t.base.push_back({c.x + s.radius * std::cos(2 * PI * (k + 0.5) / 8), c.y + s.radius * std::sin(2 * PI * (k + 0.5) / 8)});
    t.height = s.top;
    t.floorLines = 0;
    t.z0 = 10;
    t.tree = style;
    return t;
}

// One street centerline: its name ("E JEFFERSON AVE") and its path in lon/lat.
struct Street { std::string name; Polygon path; };

// Unnamed centerlines ("Unknown", blank) are private drives and stubs, not streets.
inline bool isUnnamed(const std::string& name) { return name.empty() || name.rfind("Unknown", 0) == 0; }

// Short pieces of street to hide (2 ft each, in feet): all of every unnamed drive, plus "edge
// stubs". A stub is a continuous visible run of a named street under 80 ft with no intersection
// at either end (a dead end poking in from the window's edge reads as a random snippet).
// Visible = inside the window, not under `covered` (the lot or site, drawn over the ground), and
// on actual road (a removed street can linger in the 2019 centerlines).
struct HiddenRuns {
    std::vector<std::pair<Point2, Point2>> pieces;
    bool contains(Point2 p) const {   // is p on a hidden piece?
        for (auto& [a, b] : pieces) if (pointSegmentDistance(p, a, b) < 2.5) return true;
        return false;
    }
};
inline HiddenRuns hiddenRuns(const std::vector<Street>& streets, Point2 origin, const Polygon& window,
                             const std::vector<Polygon>& covered, const std::vector<Surface>& surfaces);

// Every street centerline in the downloaded box (2019 city data).
inline std::vector<Street> readStreets(const std::string& id) {
    std::ifstream in("data/" + id + "_ctx_streets.json");
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    std::vector<Street> out;
    if (j.is_discarded() || !j.contains("features")) return out;
    for (auto& f : j["features"]) {
        if (f["geometry"].is_null() || !f["geometry"].contains("paths")) continue;
        auto& a = f["attributes"];
        std::string name;
        for (const char* k : {"STREETPREF", "STREETNAME", "STREETTYPE"})
            if (a[k].is_string()) {
                std::string part = a[k].get<std::string>();
                while (!part.empty() && part.back() == ' ') part.pop_back();
                if (!part.empty()) name += (name.empty() ? "" : " ") + part;
            }
        for (auto& path : f["geometry"]["paths"]) {
            Street s{name, {}};
            for (auto& c : path) s.path.push_back({c[0].get<double>(), c[1].get<double>()});
            if (s.path.size() >= 2) out.push_back(s);
        }
    }
    return out;
}

// Cut the segment a-b to the part inside a convex window (Cyrus-Beck: shrink the allowed range
// of t, a + t(b - a), against each window edge). Returns false if nothing is inside.
inline bool clipSegment(Point2& a, Point2& b, const Polygon& window) {
    double t0 = 0, t1 = 1, turn = 0;
    for (size_t i = 0; i < window.size(); i++) turn += window[i].x * window[(i + 1) % window.size()].y - window[(i + 1) % window.size()].x * window[i].y;
    double sign = turn > 0 ? 1 : -1;
    for (size_t i = 0; i < window.size(); i++) {
        Point2 e0 = window[i], e1 = window[(i + 1) % window.size()];
        Point2 inward = {-(e1.y - e0.y) * sign, (e1.x - e0.x) * sign};
        double start = inward.x * (a.x - e0.x) + inward.y * (a.y - e0.y);   // >= 0 means inside
        double change = inward.x * (b.x - a.x) + inward.y * (b.y - a.y);
        if (std::fabs(change) < 1e-12) { if (start < 0) return false; continue; }
        double t = -start / change;
        if (change > 0) t0 = std::max(t0, t); else t1 = std::min(t1, t);
        if (t0 > t1) return false;
    }
    Point2 na = {a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0}, nb = {a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1};
    a = na; b = nb;
    return true;
}

const double ROAD_DROP = -2.0;   // feet: roads sit below the walks (a real curb is ~6 in; shown larger to read)
const std::string CURB_STYLE = "fill='#C3C2CE' stroke='none'";
const std::string CENTERLINE_STYLE = "fill='none' stroke='white' stroke-width='1.2' stroke-dasharray='5,5'";
const std::string STREET_LABEL_STYLE =   // printed on the road, bold plus a thin same-color outline (heavier)
    "font-family='Courier New, Courier, monospace' font-size='12' font-weight='bold' fill='#7A7792' text-anchor='middle' "
    "stroke='#7A7792' stroke-width='0.5'";
const std::string TRIM_STYLE = "fill='none' stroke='#C4C2D2' stroke-width='1' stroke-dasharray='3,4'";

// Street marks inside the window, in feet:
//  - a dashed white centerline along every street, shifted sideways onto the middle of the road
//    (the 2019 centerlines don't sit exactly mid-road in the 2025 road shapes): at each piece's
//    middle, measure out to both road edges and center between them;
//  - dashes stop short of intersections (path ends shared by 3+ pieces, or by 2 streets with
//    different names): half the road's width (measured just before the corner) plus 18 ft, so they
//    end before the crossing rather than inside it; dash pieces under 8 ft (fragments) are dropped;
//  - one name per street, at the middle of its longest piece in view, printed on the ground.
// `surfaces` are in feet and uncut (for measuring the road).
inline std::vector<Ground> streetMarks(const std::vector<Street>& streets, Point2 origin, const Polygon& window,
                                       const std::vector<Surface>& surfaces, const std::vector<Polygon>& covered) {
    std::vector<std::pair<std::string, Polygon>> paths;   // name, path in feet
    std::map<std::pair<long, long>, std::vector<std::string>> ends;   // path ends, rounded to 1 ft
    auto key = [](Point2 p) { return std::make_pair(std::lround(p.x), std::lround(p.y)); };
    for (auto& st : streets) {
        Polygon ft = toFeet(st.path, origin);
        paths.push_back({st.name, ft});
        ends[key(ft.front())].push_back(st.name);
        ends[key(ft.back())].push_back(st.name);
    }
    auto isIntersection = [&](Point2 p) {
        auto& names = ends[key(p)];
        if (names.size() >= 3) return true;
        return names.size() == 2 && names[0] != names[1];
    };
    // walk `dist` ft into a path from its start (or its end), and drop that part
    auto trim = [](Polygon path, double dist, bool fromStart) {
        if (!fromStart) std::reverse(path.begin(), path.end());
        while (path.size() >= 2 && dist > 0) {
            double len = std::hypot(path[1].x - path[0].x, path[1].y - path[0].y);
            if (len <= dist) { dist -= len; path.erase(path.begin()); continue; }
            path[0] = {path[0].x + (path[1].x - path[0].x) * dist / len, path[0].y + (path[1].y - path[0].y) * dist / len};
            dist = 0;
        }
        if (!fromStart) std::reverse(path.begin(), path.end());
        return path;
    };

    std::vector<Ground> marks;
    std::map<std::string, std::pair<double, std::pair<Point2, Point2>>> longest;   // name -> (length, piece)
    HiddenRuns hidden = hiddenRuns(streets, origin, window, covered, surfaces);
    for (auto& [name, path] : paths) {
        if (path.size() < 2 || isUnnamed(name)) continue;   // drives get no lines or names
        // Half the road's width near one end of the path: 30 ft in from that end (or at the path's
        // middle if shorter), measure out to both road edges, as the centering below does.
        auto halfWidthNear = [&](const Polygon& pth, bool atStart) {
            Polygon q = pth;
            if (!atStart) std::reverse(q.begin(), q.end());
            double total = 0;
            for (size_t i = 0; i + 1 < q.size(); i++) total += std::hypot(q[i + 1].x - q[i].x, q[i + 1].y - q[i].y);
            Polygon in = trim(q, std::min(30.0, total / 2), true);
            if (in.size() < 2) return 0.0;
            Point2 m = in[0], d = {in[1].x - in[0].x, in[1].y - in[0].y};
            double len = std::hypot(d.x, d.y);
            if (len < 1e-9 || !onRoad(surfaces, m)) return 0.0;
            Point2 nrm = {-d.y / len, d.x / len};
            auto edge = [&](double side) {
                double e = 0;
                while (e < 60 && onRoad(surfaces, {m.x + nrm.x * side * (e + 1), m.y + nrm.y * side * (e + 1)})) e += 1;
                return e;
            };
            return (edge(1) + edge(-1)) / 2;
        };
        if (isIntersection(path.front())) path = trim(path, 18 + halfWidthNear(path, true), true);
        if (path.size() >= 2 && isIntersection(path.back())) path = trim(path, 18 + halfWidthNear(path, false), false);
        for (size_t i = 0; i + 1 < path.size(); i++) {
            Point2 a = path[i], b = path[i + 1];
            double len = std::hypot(b.x - a.x, b.y - a.y);
            if (len < 1) continue;
            // center this piece on the road: distance to the road's edge on each side, at its middle
            Point2 m = {(a.x + b.x) / 2, (a.y + b.y) / 2}, nrm = {-(b.y - a.y) / len, (b.x - a.x) / len};
            if (onRoad(surfaces, m)) {
                auto edge = [&](double side) {
                    double d = 0;
                    while (d < 60 && onRoad(surfaces, {m.x + nrm.x * side * (d + 1), m.y + nrm.y * side * (d + 1)})) d += 1;
                    return d;
                };
                double shift = (edge(1) - edge(-1)) / 2;
                a = {a.x + nrm.x * shift, a.y + nrm.y * shift};
                b = {b.x + nrm.x * shift, b.y + nrm.y * shift};
            }
            if (!clipSegment(a, b, window)) continue;
            double inView = std::hypot(b.x - a.x, b.y - a.y);
            if (inView < 1) continue;
            // draw only the parts that aren't hidden stubs, as separate dashed pieces
            Point2 runStart{0, 0};
            bool inRun = false;
            for (double t = 0; t <= inView; t += 2) {
                double tc = std::min(t, inView);
                Point2 p = {a.x + (b.x - a.x) * tc / inView, a.y + (b.y - a.y) * tc / inView};
                bool keep = !hidden.contains(p) && t < inView;
                if (keep && !inRun) { runStart = p; inRun = true; }
                if ((!keep || t + 2 > inView) && inRun) {
                    double runLen = std::hypot(p.x - runStart.x, p.y - runStart.y);
                    if (runLen > 8) {   // shorter pieces are fragments (e.g. a cross street clipped at the edge)
                        marks.push_back({CENTERLINE_STYLE, {runStart, p}, 1, "", ROAD_DROP});
                        if (runLen > longest[name].first) longest[name] = {runLen, {runStart, p}};
                    }
                    inRun = false;
                }
            }
        }
    }
    for (auto& [name, piece] : longest) {
        if (piece.first < 40) continue;   // too short a stretch to label
        Point2 a = piece.second.first, b = piece.second.second;
        double len = std::hypot(b.x - a.x, b.y - a.y);
        Point2 mid = {(a.x + b.x) / 2, (a.y + b.y) / 2}, d = {(b.x - a.x) / len, (b.y - a.y) / len};
        marks.push_back({STREET_LABEL_STYLE, {mid, {mid.x + d.x, mid.y + d.y}, {mid.x - d.y, mid.y + d.x}}, 2, name, ROAD_DROP});
    }
    return marks;
}

// Curbs (low detail): along every edge of the road shapes (their outer rings and their block
// holes), a strip from road level up to the ground. Cut to the window; edges lying on the
// window's border are skipped (that's the drawing's cut, not a curb).
inline std::vector<Ground> curbs(const std::vector<Surface>& surfaces, const Polygon& window) {
    auto onBorder = [&](Point2 p) {
        for (size_t i = 0; i < window.size(); i++)
            if (pointSegmentDistance(p, window[i], window[(i + 1) % window.size()]) < 0.6) return true;
        return false;
    };
    std::vector<Ground> out;
    for (auto& s : surfaces) {
        if (!isRoadCategory(s.category)) continue;
        std::vector<const Polygon*> rings = {&s.outline};   // the road's outline and each of its holes
        for (auto& h : s.holes) rings.push_back(&h);
        for (const Polygon* r : rings) {
            size_t n = r->size();
            for (size_t i = 0; i < n; i++) {
                Point2 a = (*r)[i], b = (*r)[(i + 1) % n];
                if (!clipSegment(a, b, window)) continue;
                if (std::hypot(b.x - a.x, b.y - a.y) < 0.5 || onBorder({(a.x + b.x) / 2, (a.y + b.y) / 2})) continue;
                out.push_back({CURB_STYLE, {a, b}, 3, "", ROAD_DROP});
            }
        }
    }
    return out;
}

// Cut a shape to a convex window (same as site.h's clipToLot; repeated here so this file stands alone).
inline Polygon clipToLotConvex(Polygon poly, const Polygon& window) {
    double turn = 0;
    for (size_t i = 0; i < window.size(); i++) turn += window[i].x * window[(i + 1) % window.size()].y - window[(i + 1) % window.size()].x * window[i].y;
    double sign = turn > 0 ? 1 : -1;
    for (size_t i = 0; i < window.size() && poly.size() >= 3; i++) {
        Point2 e0 = window[i], e1 = window[(i + 1) % window.size()];
        Point2 inward = {-(e1.y - e0.y) * sign, (e1.x - e0.x) * sign};
        Polygon out;
        for (size_t k = 0; k < poly.size(); k++) {
            Point2 a = poly[k], b = poly[(k + 1) % poly.size()];
            double sa = inward.x * (a.x - e0.x) + inward.y * (a.y - e0.y), sb = inward.x * (b.x - e0.x) + inward.y * (b.y - e0.y);
            if (sa >= 0) out.push_back(a);
            if ((sa >= 0) != (sb >= 0)) { double t = sa / (sa - sb); out.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}); }
        }
        poly = out;
    }
    return poly;
}

// White masks over hidden streets (unnamed drives and edge stubs, which read as random snippets):
// along each hidden centerline, a strip as wide as the measured road plus 2 ft, stopping 30 ft
// short of any named street so real roads aren't cut. Drawn over the road and curb, in feet.
inline std::vector<Ground> unnamedRoadMasks(const std::vector<Street>& streets, Point2 origin,
                                            const std::vector<Surface>& surfaces, const Polygon& window,
                                            const std::vector<Polygon>& covered) {
    HiddenRuns hidden = hiddenRuns(streets, origin, window, covered, surfaces);
    // every visible (not hidden) point of a named street, every 2 ft: masks stay 30 ft off them
    std::vector<Point2> kept;
    for (auto& st : streets) {
        if (isUnnamed(st.name)) continue;
        Polygon ft = toFeet(st.path, origin);
        for (size_t i = 0; i + 1 < ft.size(); i++) {
            double len = std::hypot(ft[i + 1].x - ft[i].x, ft[i + 1].y - ft[i].y);
            for (double t = 0; t <= len; t += 2) {
                Point2 p = {ft[i].x + (ft[i + 1].x - ft[i].x) * t / std::max(len, 1e-9),
                            ft[i].y + (ft[i + 1].y - ft[i].y) * t / std::max(len, 1e-9)};
                if (!hidden.contains(p)) kept.push_back(p);
            }
        }
    }
    auto nearKept = [&](Point2 p) {
        for (Point2 q : kept) if (std::hypot(p.x - q.x, p.y - q.y) < 30) return true;
        return false;
    };
    std::vector<Ground> masks;
    for (auto& [a, b] : hidden.pieces) {
        Point2 mid = {(a.x + b.x) / 2, (a.y + b.y) / 2};
        if (!insidePolygon(mid, window) || nearKept(mid)) continue;
        double len = std::hypot(b.x - a.x, b.y - a.y);
        if (len < 0.1) continue;
        Point2 d = {(b.x - a.x) / len, (b.y - a.y) / len}, n = {-d.y, d.x};
        double half = 15;   // half the road width, measured where the piece is on road
        if (onRoad(surfaces, mid)) {
            double l = 0, r = 0;
            while (l < 40 && onRoad(surfaces, {mid.x + n.x * (l + 1), mid.y + n.y * (l + 1)})) l += 1;
            while (r < 40 && onRoad(surfaces, {mid.x - n.x * (r + 1), mid.y - n.y * (r + 1)})) r += 1;
            half = std::max(l, r) + 2;
        }
        Polygon strip = {{a.x - d.x * 0.5 + n.x * half, a.y - d.y * 0.5 + n.y * half},
                         {b.x + d.x * 0.5 + n.x * half, b.y + d.y * 0.5 + n.y * half},
                         {b.x + d.x * 0.5 - n.x * half, b.y + d.y * 0.5 - n.y * half},
                         {a.x - d.x * 0.5 - n.x * half, a.y - d.y * 0.5 - n.y * half}};
        strip = clipToLotConvex(strip, window);
        if (strip.size() >= 3) masks.push_back({"fill='white' stroke='none'", strip, 0, ""});
    }
    return masks;
}

inline HiddenRuns hiddenRuns(const std::vector<Street>& streets, Point2 origin, const Polygon& window,
                             const std::vector<Polygon>& covered, const std::vector<Surface>& surfaces) {
    auto isCovered = [&](Point2 p) {
        for (auto& c : covered) if (insidePolygon(p, c)) return true;
        return false;
    };
    // intersections: path ends shared by 3+ pieces, or by 2 streets with different names (two
    // pieces of the same street meeting is just a break in its line, not an intersection)
    std::map<std::pair<long, long>, std::vector<std::string>> ends;
    auto key = [](Point2 p) { return std::make_pair(std::lround(p.x), std::lround(p.y)); };
    std::vector<std::pair<std::string, Polygon>> paths;
    for (auto& st : streets) {
        Polygon ft = toFeet(st.path, origin);
        paths.push_back({st.name, ft});
        ends[key(ft.front())].push_back(st.name);
        ends[key(ft.back())].push_back(st.name);
    }
    std::vector<Point2> junctions;
    for (auto& [k, names] : ends)
        if ((names.size() >= 3 || (names.size() == 2 && names[0] != names[1])) &&
            !isCovered({(double)k.first, (double)k.second}))   // an intersection under the lot isn't seen
            junctions.push_back({(double)k.first, (double)k.second});
    auto nearJunction = [&](Point2 p) {
        for (Point2 j : junctions) if (std::hypot(p.x - j.x, p.y - j.y) < 25) return true;
        return false;
    };

    HiddenRuns out;
    for (auto& [name, ft] : paths) {
        // walk the whole path in 2 ft steps, splitting it into runs of visible / not visible
        std::vector<std::pair<Point2, Point2>> run;   // the current visible run
        double runLen = 0;
        bool runTouchesJunction = false;
        auto closeRun = [&]() {
            if (!run.empty() && runLen < 80 && !runTouchesJunction)
                out.pieces.insert(out.pieces.end(), run.begin(), run.end());
            run.clear(); runLen = 0; runTouchesJunction = false;
        };
        for (size_t i = 0; i + 1 < ft.size(); i++) {
            Point2 a = ft[i], b = ft[i + 1];
            double len = std::hypot(b.x - a.x, b.y - a.y);
            for (double t = 0; t < len; t += 2) {
                double t1 = std::min(t + 2, len);
                Point2 p0 = {a.x + (b.x - a.x) * t / len, a.y + (b.y - a.y) * t / len};
                Point2 p1 = {a.x + (b.x - a.x) * t1 / len, a.y + (b.y - a.y) * t1 / len};
                Point2 mid = {(p0.x + p1.x) / 2, (p0.y + p1.y) / 2};
                if (isUnnamed(name)) { out.pieces.push_back({p0, p1}); continue; }   // drives: hide all
                bool visible = insidePolygon(mid, window) && !isCovered(mid) && onRoad(surfaces, mid);
                if (!visible) { closeRun(); continue; }
                run.push_back({p0, p1});
                runLen += t1 - t;
                if (nearJunction(mid)) runTouchesJunction = true;
            }
        }
        closeRun();
    }
    return out;
}
