// Step 3 of build.sh (C++ port of 3_cluster_view.py): draw one cluster with EVERY existing building around
// it, so new and existing compare directly.
// Writes <out dir>/<NN>.svg (NN = cluster id). No title: the map page shows the caption.
//
// Layers, back to front:
//   1. road surfaces around the drawings (2025 paved data, the same layer the C++ draws its roads from;
//      flat, no curbs or sidewalks, so each drawing reads as a more detailed inset)
//   2. each drawing's ground, street names, lot
//   3. each drawing's shadows              4. 3D, one depth order for everything: existing buildings
//      (2020 city footprints, extruded) and each drawing's permit building(s) + trees
// The drawings' own gray neighbors are dropped: the full set of existing buildings replaces them.
//
// Downloads are cached by the area they cover (not by cluster number, which changes when clusters do).
//
// build: g++ -std=c++17 -O1 -I../massing cluster_view.cpp -o cache/cluster_view
// usage: cache/cluster_view <clusters.json> <drawings_index.json> <cluster id> <cache dir> <out dir>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "nlohmann/json.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;
using Pt = std::pair<double, double>;
using Poly = std::vector<Pt>;
const double MARGIN_FT = 300;

// --- Projection: identical to massing/parcel.h + geometry.h, one fixed origin for the whole city ---
const double FT_PER_DEG_LAT = 364000, A = M_PI / 6, LON0 = -83.1, LAT0 = 42.36;
Pt feet(double lon, double lat) {
    return {(lon - LON0) * FT_PER_DEG_LAT * std::cos(LAT0 * (M_PI / 180)), (lat - LAT0) * FT_PER_DEG_LAT};
}
Pt iso(double x, double y, double z = 0) { return {(x - y) * std::cos(A), (x + y) * std::sin(A) - z}; }
Pt iso(Pt p, double z = 0) { return iso(p.first, p.second, z); }

bool inside(Pt pt, const Poly& poly) {
    bool hit = false;
    for (size_t i = 0; i < poly.size(); i++) {
        auto [x1, y1] = poly[i];
        auto [x2, y2] = poly[(i + 1) % poly.size()];
        if ((y1 > pt.second) != (y2 > pt.second) && pt.first < x1 + (pt.second - y1) * (x2 - x1) / (y2 - y1)) hit = !hit;
    }
    return hit;
}

std::string fmt1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
std::string pointsText(const Poly& pts) {
    std::string s;
    for (auto& [x, y] : pts) s += (s.empty() ? "" : " ") + fmt1(x) + "," + fmt1(y);
    return s;
}
std::string readFile(const std::string& path) { std::ifstream f(path); std::stringstream s; s << f.rdbuf(); return s.str(); }

// --- City data by bounding box, paged (the server returns at most 1000 features per request), cached ---
std::string urlEncode(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += c;
        else { char b[4]; std::snprintf(b, sizeof b, "%%%02X", c); out += b; }
    }
    return out;
}
json fetch(const std::string& layer, const std::string& fields, const double box[4], const std::string& path, int layerId = 0) {
    if (fs::exists(path)) return json::parse(readFile(path))["features"];
    json feats = json::array();
    char boxText[128];
    std::snprintf(boxText, sizeof boxText, "%.6f,%.6f,%.6f,%.6f", box[0], box[1], box[2], box[3]);
    for (int offset = 0;;) {
        std::string q = "where=1%3D1&geometry=" + urlEncode(boxText) + "&geometryType=esriGeometryEnvelope&inSR=4326"
                        "&spatialRel=esriSpatialRelIntersects&outFields=" + urlEncode(fields) +
                        "&outSR=4326&f=geojson&resultOffset=" + std::to_string(offset);
        std::string url = "https://services2.arcgis.com/qvkbeam7Wirps6zC/ArcGIS/rest/services/" + urlEncode(layer) +
                          "/FeatureServer/" + std::to_string(layerId) + "/query?" + q;
        std::string tmp = path + ".page";
        if (std::system(("curl -s --http1.1 --retry 3 -o '" + tmp + "' '" + url + "'").c_str()) != 0)
            throw std::runtime_error("download failed: " + url);
        json page = json::parse(readFile(tmp));
        fs::remove(tmp);
        for (auto& f : page["features"]) feats.push_back(f);
        offset += (int)page["features"].size();
        bool more = page.contains("properties") && page["properties"].value("exceededTransferLimit", false);
        if (!more || page["features"].empty()) break;
    }
    std::ofstream(path) << json{{"features", feats}}.dump();
    return feats;
}

// --- Splitting a drawing SVG into layers (one shape per line, as the C++ writes them) ---
const std::string LOT = "fill='#EBD5D3'", TITLE = "fill='#C8372D'", WINDOW = "stroke='#C4C2D2'";
const std::vector<std::string> CONTEXT = {"fill='#C4C3D3'", "fill='#DADAE6'"};   // the drawing's gray neighbors
bool has(const std::string& line, const std::vector<std::string>& any) {
    for (auto& a : any) if (line.find(a) != std::string::npos) return true;
    return false;
}
bool startsWith(const std::string& s, const std::string& p) { return s.rfind(p, 0) == 0; }
Poly pointsOf(const std::string& line) {
    Poly out;
    size_t a = line.find("points='");
    if (a == std::string::npos) return out;
    a += 8;
    std::stringstream pts(line.substr(a, line.find('\'', a) - a));
    for (std::string q; pts >> q;) out.push_back({std::stod(q.substr(0, q.find(','))), std::stod(q.substr(q.find(',') + 1))});
    return out;
}
struct Layers { std::vector<std::string> ground, labels, lots; std::vector<std::vector<std::string>> shadows; std::vector<std::string> solid; };
Layers layersOf(const std::string& svg) {
    Layers L;
    bool afterLot = false;
    std::vector<std::string> group;
    bool inGroup = false;
    std::ifstream f(svg);
    for (std::string line; std::getline(f, line);) {
        size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        line = a == std::string::npos ? "" : line.substr(a, b - a + 1);
        if (line.empty() || startsWith(line, "<svg") || startsWith(line, "</svg") || startsWith(line, "<desc") ||
            startsWith(line, "<metadata") || line.find(TITLE) != std::string::npos) continue;
        if (line.find(LOT) != std::string::npos) { afterLot = true; L.lots.push_back(line); continue; }
        if (!afterLot) {
            // Skip the white masks the C++ lays over unnamed drives/stubs at a card's edge (context.h
            // unnamedRoadMasks): right for a lone card, but here those roads continue past the drawing.
            if (line.find(WINDOW) != std::string::npos || line.find("fill='white'") != std::string::npos) continue;
            (startsWith(line, "<text") ? L.labels : L.ground).push_back(line);
            continue;
        }
        if (startsWith(line, "<g opacity")) { group = {line}; inGroup = true; continue; }
        if (inGroup) {
            group.push_back(line);
            if (line == "</g>") { L.shadows.push_back(group); inGroup = false; }
            continue;
        }
        if (!has(line, CONTEXT)) L.solid.push_back(line);   // keep permit buildings and trees only
    }
    return L;
}

// Convex hull, monotone chain.
Poly hull(Poly pts) {
    std::sort(pts.begin(), pts.end());
    pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
    if (pts.size() < 3) return pts;
    auto cross = [](Pt o, Pt a, Pt b) { return (a.first - o.first) * (b.second - o.second) - (a.second - o.second) * (b.first - o.first); };
    Poly lo, hi;
    for (auto& p : pts) {
        while (lo.size() >= 2 && cross(lo[lo.size() - 2], lo.back(), p) <= 0) lo.pop_back();
        lo.push_back(p);
    }
    for (auto it = pts.rbegin(); it != pts.rend(); ++it) {
        while (hi.size() >= 2 && cross(hi[hi.size() - 2], hi.back(), *it) <= 0) hi.pop_back();
        hi.push_back(*it);
    }
    lo.pop_back(); hi.pop_back();
    lo.insert(lo.end(), hi.begin(), hi.end());
    return lo;
}

// Screen point -> ground (feet), the inverse isometric at z = 0.
Pt ground(double X, double Y) {
    double c = std::cos(A), s = std::sin(A);
    return {(X / c + Y / s) / 2, (Y / s - X / c) / 2};
}

double ringArea(const Poly& r) {
    double s = 0;
    for (size_t i = 0; i < r.size(); i++) s += r[i].first * r[(i + 1) % r.size()].second - r[(i + 1) % r.size()].first * r[i].second;
    return std::abs(s) / 2;
}

// Every polygon of a GeoJSON geometry, as lists of rings (lon/lat).
std::vector<std::vector<Poly>> polygonsOf(const json& g) {
    std::vector<std::vector<Poly>> out;
    auto poly = [](const json& p) {
        std::vector<Poly> rings;
        for (auto& r : p) { Poly ring; for (auto& q : r) ring.push_back({q[0], q[1]}); rings.push_back(ring); }
        return rings;
    };
    if (g["type"] == "Polygon") out.push_back(poly(g["coordinates"]));
    else for (auto& p : g["coordinates"]) out.push_back(poly(p));
    return out;
}

// Tag every shape with the stage that made it and what it is (class='s1 road', ...). Invisible in the normal
// picture; a diagnostic view recolors by these tags. s1 = from the permit drawing (C++), s2 = added here.
const std::vector<std::pair<std::string, std::string>> S1_TYPES = {
    {"fill='#D3D2DA'", "road"}, {"fill='#C3C2CE'", "curb"}, {"fill='#DEDDE4'", "parking"}, {"fill='#E4E3E9'", "paved"},
    {"fill='#CFCFCF'", "paved"}, {"fill='#ECEBF0'", "walk"}, {"stroke='#D6D5E0'", "joint"}, {"stroke-dasharray='5,5'", "centerline"},
    {"fill='#EBD5D3'", "lot"}, {"fill='#3C3460'", "shadow"}, {"fill='#8C7B6B'", "tree"}, {"fill='#9DB38A'", "tree"},
    {"stroke='#B4B1CC'", "floor"}, {"fill='#6461AB'", "permit"}, {"fill='#7D7AB9'", "permit"}, {"fill='#E0A526'", "permit"},
    {"fill='#EDC15A'", "permit"}};
std::string tagLine(const std::string& line) {
    std::string head;
    for (std::string h : {"polygon", "polyline", "line", "text", "path"}) {
        std::string p = "<" + h;
        if (startsWith(line, p) && line.size() > p.size() && !std::isalnum((unsigned char)line[p.size()])) { head = h; break; }
    }
    if (head.empty() || line.find("class=") != std::string::npos) return line;   // not a shape, or already tagged
    std::string kind;
    if (head == "text") kind = line.find("Helvetica") != std::string::npos ? "s0 title" : "s1 label";
    else if (head == "polyline" && line.find("stroke=") == std::string::npos && line.find("fill=") == std::string::npos)
        kind = "s2 street";
    else if (has(line, CONTEXT)) kind = "s2 existing";                            // this program's existing buildings
    else {
        kind = "s1 other";
        for (auto& [k, t] : S1_TYPES) if (line.find(k) != std::string::npos) { kind = "s1 " + t; break; }
    }
    return "<" + head + " class='" + kind + "'" + line.substr(head.size() + 1);
}

int main(int argc, char** argv) {
    if (argc < 6) { std::cerr << "usage: cluster_view <clusters.json> <drawings_index.json> <cluster id> <cache dir> <out dir>\n"; return 1; }
    std::string clustersPath = argv[1], indexPath = argv[2], cache = argv[4], outDir = argv[5];
    int cid = std::stoi(argv[3]);
    fs::create_directories(cache); fs::create_directories(outDir);

    // --- The cluster and its drawings ---
    json clusters = json::parse(readFile(clustersPath)), index = json::parse(readFile(indexPath));
    json cluster;
    for (auto& c : clusters) if (c["id"] == cid) cluster = c;
    struct Drawing { json d; double ox, oy; Layers layers; };
    std::vector<Drawing> mine;
    for (int i : cluster["members"]) {
        json d = index[i];
        mine.push_back({d, d["ox"], d["oy"], layersOf(d["svg"])});
    }
    auto depthOf = [](const json& d) { return iso(feet(d["lonlat"][0], d["lonlat"][1])).second; };
    std::vector<Poly> lots;
    for (auto& m : mine)
        for (auto& l : m.layers.lots) { Poly p; for (auto [x, y] : pointsOf(l)) p.push_back({x + m.ox, y + m.oy}); lots.push_back(p); }
    // Each drawing's permit building(s) on screen (purple/amber faces only, not trees): a box and the lot's depth.
    const std::vector<std::string> PERMIT = {"fill='#6461AB'", "fill='#7D7AB9'", "fill='#E0A526'", "fill='#EDC15A'"};
    struct Box { double x0, y0, x1, y1, depth; };
    std::vector<Box> permitBoxes;
    for (auto& m : mine) {
        Box b{1e18, 1e18, -1e18, -1e18, depthOf(m.d)};
        bool any = false;
        for (auto& l : m.layers.solid)
            if (has(l, PERMIT))
                for (auto [x, y] : pointsOf(l)) {
                    any = true;
                    b.x0 = std::min(b.x0, x + m.ox); b.y0 = std::min(b.y0, y + m.oy);
                    b.x1 = std::max(b.x1, x + m.ox); b.y1 = std::max(b.y1, y + m.oy);
                }
        if (any) permitBoxes.push_back(b);
    }

    // Each drawing's permit footprint on the ground (feet): the bottom edge of every permit wall, turned back
    // from screen to ground, wrapped in a convex hull. Like the C++, an existing building that overlaps it is
    // an older building where the new one goes, so it is left out.
    const std::vector<std::string> WALLS = {"fill='#6461AB'", "fill='#E0A526'"};
    std::vector<Poly> footprints;
    for (auto& m : mine) {
        Poly pts;
        for (auto& l : m.layers.solid) {
            if (!has(l, WALLS)) continue;
            Poly p = pointsOf(l);
            std::stable_sort(p.begin(), p.end(), [](Pt a, Pt b) { return a.second > b.second; });   // lowest on screen first
            for (size_t k = 0; k < std::min<size_t>(2, p.size()); k++) pts.push_back(ground(p[k].first + m.ox, p[k].second + m.oy));
        }
        if (pts.size() >= 3) footprints.push_back(hull(pts));
    }

    // Area = the cluster's lots plus MARGIN_FT, as a lon/lat box for the downloads.
    double dlat = MARGIN_FT / FT_PER_DEG_LAT, dlon = dlat / std::cos(LAT0 * (M_PI / 180));
    double box[4] = {1e18, 1e18, -1e18, -1e18};
    for (auto& m : mine) {
        double lon = m.d["lonlat"][0], lat = m.d["lonlat"][1];
        box[0] = std::min(box[0], lon - dlon); box[1] = std::min(box[1], lat - dlat);
        box[2] = std::max(box[2], lon + dlon); box[3] = std::max(box[3], lat + dlat);
    }
    char area[128];
    std::snprintf(area, sizeof area, "%.5f_%.5f_%.5f_%.5f", box[0], box[1], box[2], box[3]);
    json buildings = fetch("Detroit_Building_Footprints_(Public_Safety)", "bldgType,STORIES,MEDIAN_HGT", box,
                           cache + "/buildings_" + area + ".json");
    json surfaces = fetch("DWSD_Impervious_Surfaces_2025", "CateTitle", box, cache + "/surfaces_" + area + ".json", 155);

    // --- Existing buildings as prisms: visible walls (facing the viewer), then the roof ---
    const std::string WALL = "fill='#C4C3D3' stroke='white' stroke-width='1.5'", ROOF = "fill='#DADAE6' stroke='white' stroke-width='1.5'";
    const std::string FADED = " fill-opacity='0.4' stroke-opacity='0.4'";
    std::vector<std::pair<double, std::vector<std::string>>> items;   // (depth, svg lines); larger depth = nearer, drawn later
    int skippedOnLot = 0, skippedUnder = 0, nExisting = 0;
    for (auto& f : buildings) {
        if (f["geometry"].is_null()) continue;
        const json& a = f["properties"];
        for (auto& rings : polygonsOf(f["geometry"])) {
            Poly ring;
            for (auto [lon, lat] : rings[0]) ring.push_back(feet(lon, lat));
            if (!ring.empty() && ring.front() == ring.back()) ring.pop_back();
            if (ring.size() < 3) continue;
            double cx = 0, cy = 0;
            for (auto [x, y] : ring) { cx += x; cy += y; }
            cx /= ring.size(); cy /= ring.size();
            bool onLot = false;
            for (auto& lot : lots) onLot = onLot || inside(iso(cx, cy), lot);
            if (onLot) { skippedOnLot++; continue; }                                 // replaced / drawn by the permit
            bool under = false;
            for (auto& fp : footprints) {
                for (auto& p : ring) under = under || inside(p, fp);
                under = under || inside({cx, cy}, fp);
                for (auto& p : fp) under = under || inside(p, ring);
            }
            if (under) { skippedUnder++; continue; }                                 // where the new one stands
            auto number = [&](const char* key) { return a.contains(key) && a[key].is_number() ? a[key].get<double>() : 0.0; };
            double h = number("MEDIAN_HGT");                                          // the C++ rule: measured height,
            if (!(h > 0)) h = 12 * (number("STORIES") != 0 ? number("STORIES") : 1.0);  // else 12 ft per story (1 if unknown)
            double area2 = 0;
            for (size_t i = 0; i < ring.size(); i++)
                area2 += ring[i].first * ring[(i + 1) % ring.size()].second - ring[(i + 1) % ring.size()].first * ring[i].second;
            if (area2 < 0) std::reverse(ring.begin(), ring.end());                    // counterclockwise
            std::vector<std::pair<double, Poly>> walls;
            for (size_t i = 0; i < ring.size(); i++) {
                auto [x1, y1] = ring[i];
                auto [x2, y2] = ring[(i + 1) % ring.size()];
                if ((y2 - y1) + (x1 - x2) <= 0) continue;    // outward normal (dy, -dx) faces away from the viewer
                walls.push_back({(x1 + x2 + y1 + y2) / 2, {iso(x1, y1), iso(x2, y2), iso(x2, y2, h), iso(x1, y1, h)}});
            }
            Poly roof;
            for (auto& p : ring) roof.push_back(iso(p, h));
            // Like the C++: an existing building in front of a permit building is faded so the new one stays visible.
            double depth = iso(cx, cy).second, hx0 = 1e18, hy0 = 1e18, hx1 = -1e18, hy1 = -1e18;
            auto grow = [&](Pt p) { hx0 = std::min(hx0, p.first); hy0 = std::min(hy0, p.second); hx1 = std::max(hx1, p.first); hy1 = std::max(hy1, p.second); };
            for (auto& [_, w] : walls) for (auto& p : w) grow(p);
            for (auto& p : roof) grow(p);
            bool inFront = false;
            for (auto& b : permitBoxes) inFront = inFront || (hx0 < b.x1 && hx1 > b.x0 && hy0 < b.y1 && hy1 > b.y0 && depth > b.depth);
            std::string extra = inFront ? FADED : "";
            std::sort(walls.begin(), walls.end());
            std::vector<std::string> lines;
            for (auto& [_, w] : walls) lines.push_back("<polygon " + WALL + extra + " stroke-linejoin='round' points='" + pointsText(w) + "'/>");
            lines.push_back("<polygon " + ROOF + extra + " stroke-linejoin='round' points='" + pointsText(roof) + "'/>");
            items.push_back({depth, lines});
            nExisting++;
        }
    }
    for (auto& m : mine) {                                 // each drawing's permit building(s) + trees, at its lot's depth
        std::vector<std::string> lines = {"<g transform='translate(" + fmt1(m.ox) + "," + fmt1(m.oy) + ")'>"};
        lines.insert(lines.end(), m.layers.solid.begin(), m.layers.solid.end());
        lines.push_back("</g>");
        items.push_back({depthOf(m.d), lines});
    }

    // --- Frame: the cluster's drawings plus margin, at 1 px = 1 ft (shrunk only if over 3000 px) ---
    Poly corners = {iso(feet(box[0], box[1])), iso(feet(box[2], box[1])), iso(feet(box[2], box[3])), iso(feet(box[0], box[3]))};
    double vx0 = 1e18, vy0 = 1e18, vx1 = -1e18, vy1 = -1e18;
    for (auto [x, y] : corners) { vx0 = std::min(vx0, x); vy0 = std::min(vy0, y); vx1 = std::max(vx1, x); vy1 = std::max(vy1, y); }
    double vw = vx1 - vx0, vh = vy1 - vy0, scale = std::min(1.0, 3000 / std::max(vw, vh));
    char head[512];
    std::snprintf(head, sizeof head, "<svg xmlns='http://www.w3.org/2000/svg' width='%.0f' height='%.0f' viewBox='%.1f %.1f %.1f %.1f'>",
                  vw * scale, vh * scale, vx0, vy0, vw, vh);
    std::vector<std::string> out = {head, "<rect x='" + fmt1(vx0) + "' y='" + fmt1(vy0) + "' width='" + fmt1(vw) + "' height='" + fmt1(vh) + "' fill='#f6f5f2'/>"};

    // Road surfaces, C++ rules (context.h readSurfaces): CateTitle road / unpaved_road / bridge; a polygon's inner
    // rings are holes (the blocks); a road piece under 2,000 sq ft standing alone is a data fragment, skipped.
    int nRoads = 0;
    for (auto& f : surfaces) {
        if (f["geometry"].is_null()) continue;
        std::string cat = f["properties"]["CateTitle"].is_string() ? f["properties"]["CateTitle"].get<std::string>() : "";
        if (cat != "road" && cat != "unpaved_road" && cat != "bridge") continue;
        // All of a record's outlines go in ONE shape with the even-odd rule: an outline inside another is a hole,
        // however the download grouped them (large road networks list some blocks as separate polygons).
        std::vector<Poly> rings;
        for (auto& poly : polygonsOf(f["geometry"]))
            for (auto& r : poly) { Poly ft; for (auto [lon, lat] : r) ft.push_back(feet(lon, lat)); rings.push_back(ft); }
        double biggest = 0;
        for (auto& r : rings) biggest = std::max(biggest, ringArea(r));
        if (rings.empty() || biggest < 2000) continue;
        std::string d;
        for (auto& r : rings) {
            std::string part;
            for (auto& p : r) { Pt q = iso(p); part += (part.empty() ? "M" : " L") + fmt1(q.first) + "," + fmt1(q.second); }
            d += (d.empty() ? "" : " ") + part + "Z";
        }
        out.push_back("<path class='s2 road' fill='#D3D2DA' fill-rule='evenodd' d='" + d + "'/>");
        nRoads++;
    }
    // Ground, street names (each name once per view), lots.
    std::regex matrixRe(R"(matrix\(([^)]*)\))"), textRe(R"(>([^<]*)</text>)");
    std::vector<std::string> keptNames;
    for (int layer = 0; layer < 3; layer++)
        for (auto& m : mine) {
            out.push_back("<g transform='translate(" + fmt1(m.ox) + "," + fmt1(m.oy) + ")'>");
            auto& lines = layer == 0 ? m.layers.ground : layer == 1 ? m.layers.labels : m.layers.lots;
            for (auto& l : lines) {
                std::smatch mm, tm;
                if (layer == 1 && std::regex_search(l, mm, matrixRe) && std::regex_search(l, tm, textRe)) {
                    std::string name = tm[1];
                    if (std::find(keptNames.begin(), keptNames.end(), name) != keptNames.end()) continue;
                    keptNames.push_back(name);
                }
                out.push_back(l);
            }
            out.push_back("</g>");
        }
    for (auto& m : mine) {                                 // shadows
        out.push_back("<g transform='translate(" + fmt1(m.ox) + "," + fmt1(m.oy) + ")'>");
        for (auto& grp : m.layers.shadows) out.insert(out.end(), grp.begin(), grp.end());
        out.push_back("</g>");
    }
    std::stable_sort(items.begin(), items.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& [_, lines] : items) out.insert(out.end(), lines.begin(), lines.end());
    out.push_back("</svg>");

    char name[16];
    std::snprintf(name, sizeof name, "%02d", cid);
    std::ofstream svg(outDir + "/" + name + ".svg");
    for (size_t i = 0; i < out.size(); i++) svg << (i ? "\n" : "") << tagLine(out[i]);
    std::printf("%s: %zu drawings, %d existing buildings drawn, %d on permit lots + %d under new buildings skipped, %d road shapes, %.0fx%.0f px\n",
                name, mine.size(), nExisting, skippedOnLot, skippedUnder, nRoads, vw * scale, vh * scale);
}
