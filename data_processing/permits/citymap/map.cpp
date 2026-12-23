// Step 4 of build.sh (C++ port of 4_map.py): the city map page. Clusters with equal-size click areas
// (David's sketch, 2026-10-16). Each cluster's lots are grown outward ON THE GROUND (sharp, mitred corners,
// so they follow the lot edges and project to the drawings' angles) until the area on screen is TARGET
// px^2; where neighbors' areas would overlap, each keeps only the part nearer its own cluster.
//
// Shape operations (merging lots, growing outlines, overlaps) use Clipper2 (clipper2/, Boost license).
// The page's HTML/CSS/JS is map_page.html; this program fills in its @@NAME@@ placeholders.
//
// build: g++ -std=c++17 -O1 -I../massing -Iclipper2/include map.cpp clipper2/src/*.cpp -o cache/map
// usage: cache/map <neighborhoods.geojson> <water.geojson[,more]> <drawings_index.json> <clusters.json>
//                  <massing data dir> <C++ run log> <cluster views dir> <out.html> <permits csv> <map_page.html>
#include <algorithm>
#include <cctype>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "clipper2/clipper.h"
#include "csv.h"
#include "nlohmann/json.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;
using namespace Clipper2Lib;
using Pt = std::pair<double, double>;

const double TARGET = 1100 * 0.75 * 0.75 / 2;   // click area per cluster, map px^2 (half the 2026-10 size)
const double c30 = std::cos(M_PI / 6), s30 = std::sin(M_PI / 6);
const double LON0 = -83.1, LAT0 = 42.36, FT = 364000;
const int W = 1600, PAD = 60;

Pt feet(double lon, double lat) { return {(lon - LON0) * FT * std::cos(LAT0 * (M_PI / 180)), (lat - LAT0) * FT}; }
Pt viewC(Pt p) { return {(p.first + p.second) * c30, (p.first - p.second) * s30}; }   // river at the bottom, not mirrored

std::string readFile(const std::string& path) { std::ifstream f(path); std::stringstream s; s << f.rdbuf(); return s.str(); }

// The box around a cluster view's permit buildings (new construction and renovation), as shares of the picture:
// {left, top, right, bottom}, each 0..1. Found by their colors: every polygon filled with one of the four
// permit colors counts, after the moves (translate / matrix) of the groups it sits in. The page uses it on
// phones to center the picture on the buildings and make them as large as the space allows.
// Returns an empty array if the file has no viewBox or no permit-colored polygon.
json permitBox(const std::string& svgPath) {
    static const std::set<std::string> PERMIT = {"#6461AB", "#7D7AB9", "#E0A526", "#EDC15A"};
    std::string s = readFile(svgPath);
    std::smatch m;
    if (!std::regex_search(s, m, std::regex(R"(viewBox='([-\d.]+) ([-\d.]+) ([-\d.]+) ([-\d.]+)')"))) return json::array();
    double vx = std::stod(m[1]), vy = std::stod(m[2]), vw = std::stod(m[3]), vh = std::stod(m[4]);

    using Affine = std::array<double, 6>;   // a b c d e f: x' = a x + c y + e, y' = b x + d y + f (SVG's order)
    auto times = [](const Affine& p, const Affine& q) {   // p then q inside it: p * q
        return Affine{p[0] * q[0] + p[2] * q[1], p[1] * q[0] + p[3] * q[1], p[0] * q[2] + p[2] * q[3],
                      p[1] * q[2] + p[3] * q[3], p[0] * q[4] + p[2] * q[5] + p[4], p[1] * q[4] + p[3] * q[5] + p[5]};
    };
    auto parse = [](const std::string& tag) {   // a <g>'s own transform (translate or matrix), else none
        std::smatch t;
        if (std::regex_search(tag, t, std::regex(R"(translate\(([-\d.]+)[ ,]+([-\d.]+)\))")))
            return Affine{1, 0, 0, 1, std::stod(t[1]), std::stod(t[2])};
        if (std::regex_search(tag, t, std::regex(R"(matrix\(([-\d.]+)[ ,]+([-\d.]+)[ ,]+([-\d.]+)[ ,]+([-\d.]+)[ ,]+([-\d.]+)[ ,]+([-\d.]+)\))")))
            return Affine{std::stod(t[1]), std::stod(t[2]), std::stod(t[3]), std::stod(t[4]), std::stod(t[5]), std::stod(t[6])};
        return Affine{1, 0, 0, 1, 0, 0};
    };

    std::vector<Affine> stack = {{1, 0, 0, 1, 0, 0}};   // the combined move of the groups we are inside
    double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
    static const std::regex TAG(R"(<(/?)(g|polygon)\b([^>]*?)(/?)>)"), FILL(R"(fill='(#[0-9A-Fa-f]{6})')"),
                            POINTS(R"(points='([^']*)')"), NUM(R"([-\d.eE]+)");
    for (auto it = std::sregex_iterator(s.begin(), s.end(), TAG); it != std::sregex_iterator(); ++it) {
        const auto& t = *it;
        std::string closing = t[1], name = t[2], attrs = t[3], self = t[4];
        if (name == "g") {
            if (!closing.empty()) { if (stack.size() > 1) stack.pop_back(); }
            else if (self.empty()) stack.push_back(times(stack.back(), parse(attrs)));
            continue;
        }
        std::smatch f, p;
        if (!std::regex_search(attrs, f, FILL)) continue;
        std::string color = f[1];
        std::transform(color.begin(), color.end(), color.begin(), ::toupper);
        if (!PERMIT.count(color) || !std::regex_search(attrs, p, POINTS)) continue;
        std::string pts = p[1];
        std::vector<double> v;
        for (auto n = std::sregex_iterator(pts.begin(), pts.end(), NUM); n != std::sregex_iterator(); ++n) v.push_back(std::stod(n->str()));
        const Affine& a = stack.back();
        for (size_t i = 0; i + 1 < v.size(); i += 2) {
            double x = a[0] * v[i] + a[2] * v[i + 1] + a[4], y = a[1] * v[i] + a[3] * v[i + 1] + a[5];
            x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
        }
    }
    if (x0 > x1) return json::array();
    auto share = [](double v) { return std::round(v * 10000) / 10000; };
    return {share((x0 - vx) / vw), share((y0 - vy) / vh), share((x1 - vx) / vw), share((y1 - vy) / vh)};
}
std::string f1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
std::string pointsText(const PathD& p) {
    std::string s;
    for (auto& q : p) s += (s.empty() ? "" : " ") + f1(q.x) + "," + f1(q.y);
    return s;
}

// The outer ring of each polygon in a GeoJSON geometry (Polygon or MultiPolygon), lon/lat.
std::vector<json> outerRings(const json& g) {
    std::vector<json> out;
    if (g["type"] == "Polygon") out.push_back(g["coordinates"][0]);
    else for (auto& p : g["coordinates"]) out.push_back(p[0]);
    return out;
}

// --- Shapes: a shape is a set of rings (Clipper2 PathsD); outer rings and holes run opposite ways ---
const int PRECISION = 2;   // Clipper2 works on integers: coordinates kept to 0.01
double areaOf(const PathsD& g) { return std::abs(Area(g)); }
PathsD unionOf(PathsD rings) {   // every ring turned the same way first, so overlapping lots merge (never cancel)
    for (auto& r : rings) if (Area(r) < 0) std::reverse(r.begin(), r.end());
    return Union(rings, FillRule::NonZero, PRECISION);
}
PathsD grow(const PathsD& g, double d) {   // outward by d, sharp corners (cut off past 3 x d, like the Python)
    return InflatePaths(g, d, JoinType::Miter, EndType::Polygon, 3.0, PRECISION);
}
PathsD outers(const PathsD& g) {   // the outer rings only (no holes), as Clipper2 hands them back
    double sign = 0;
    for (auto& r : g) if (std::abs(Area(r)) > std::abs(sign)) sign = Area(r);   // the biggest ring is an outer one
    PathsD out;
    for (auto& r : g) if (Area(r) * sign > 0) out.push_back(r);
    return out;
}
PointD centroid(const PathsD& g) {   // area-weighted center; holes count against
    double a = 0, cx = 0, cy = 0;
    for (auto& r : g)
        for (size_t i = 0; i < r.size(); i++) {
            const PointD &p = r[i], &q = r[(i + 1) % r.size()];
            double cross = p.x * q.y - q.x * p.y;
            a += cross; cx += (p.x + q.x) * cross; cy += (p.y + q.y) * cross;
        }
    return {cx / (3 * a), cy / (3 * a)};
}
PathD largest(const PathsD& g) {   // the largest outer ring of a (rarely) split shape
    PathsD o = outers(g);
    return *std::max_element(o.begin(), o.end(), [](auto& a, auto& b) { return std::abs(Area(a)) < std::abs(Area(b)); });
}
// The part of a convex polygon on point a's side of the line halfway between a and b (Sutherland-Hodgman).
PathD keepNearer(const PathD& poly, PointD a, PointD b) {
    PointD mid{(a.x + b.x) / 2, (a.y + b.y) / 2}, dir{b.x - a.x, b.y - a.y};
    auto side = [&](PointD p) { return (p.x - mid.x) * dir.x + (p.y - mid.y) * dir.y; };   // <= 0: nearer a
    PathD out;
    for (size_t i = 0; i < poly.size(); i++) {
        PointD p = poly[i], q = poly[(i + 1) % poly.size()];
        double sp = side(p), sq = side(q);
        if (sp <= 0) out.push_back(p);
        if ((sp < 0) != (sq < 0) && sp != sq) {
            double t = sp / (sp - sq);
            out.push_back({p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t});
        }
    }
    return out;
}

// Python's str.title() for street names, minus its quirk ("14th" stays "14th", not "14Th"): each word's
// first letter upper case, the rest lower.
std::string titleCase(const std::string& s) {
    std::string out = s;
    bool start = true;
    for (char& c : out) {
        if (c == ' ') { start = true; continue; }
        c = start ? (char)std::toupper((unsigned char)c) : (char)std::tolower((unsigned char)c);
        start = false;
    }
    return out;
}

int main(int argc, char** argv) {
    if (argc < 11) { std::cerr << "usage: map <nbhds> <water[,more]> <index> <clusters> <data dir> <run log> <views dir> <out.html> <csv> <map_page.html>\n"; return 1; }
    std::string nbhdPath = argv[1], waterPaths = argv[2], indexPath = argv[3], clustersPath = argv[4], dataDir = argv[5],
                runLog = argv[6], viewsDir = argv[7], outPath = argv[8], csvPath = argv[9], pagePath = argv[10];

    json nb = json::parse(readFile(nbhdPath))["features"];
    json index = json::parse(readFile(indexPath)), clusters = json::parse(readFile(clustersPath));

    // --- The frame: the city's neighborhoods, W px wide plus PAD all round ---
    double X0 = 1e18, Y0 = 1e18, X1 = -1e18, Y1 = -1e18;
    for (auto& f : nb)
        for (auto& r : outerRings(f["geometry"]))
            for (auto& q : r) {
                Pt p = viewC(feet(q[0], q[1]));
                X0 = std::min(X0, p.first); Y0 = std::min(Y0, p.second); X1 = std::max(X1, p.first); Y1 = std::max(Y1, p.second);
            }
    double K = (W - 2.0 * PAD) / (X1 - X0);
    int H = (int)((Y1 - Y0) * K + 2 * PAD);
    auto scr = [&](Pt v) { return PointD{PAD + (v.first - X0) * K, PAD + (v.second - Y0) * K}; };   // view-C feet -> screen px
    auto fromLonLat = [&](const json& q) { return scr(viewC(feet(q[0], q[1]))); };

    // --- Lot outlines (same rules as the other steps: siblings for condo composites, retired IDs via the run log) ---
    std::map<std::string, std::string> replaced;
    {
        std::ifstream log(runLog);
        std::string line, last;
        std::regex rowLine(R"(^row \d+: (\S+))"), usingLine(R"(using current parcel (\S+))");
        std::smatch m;
        while (std::getline(log, line)) {
            if (std::regex_search(line, m, rowLine)) last = m[1];
            if (std::regex_search(line, m, usingLine)) replaced[last] = m[1];
        }
    }
    auto lotRings = [&](const json& d) {
        std::string pid = d["parcel"], sib = dataDir + "/" + pid.substr(0, pid.find('.')) + "_siblings.json";
        json feats = json::array();
        if (d["composite"] && fs::exists(sib)) feats = json::parse(readFile(sib))["features"];
        if (feats.empty() && fs::exists(dataDir + "/" + pid + ".json")) feats = json::parse(readFile(dataDir + "/" + pid + ".json"))["features"];
        if (feats.empty() && replaced.count(pid)) {
            json nearby = json::parse(readFile(dataDir + "/" + pid + "_nearby.json"));
            for (auto& f : nearby["features"]) if (f["properties"]["parcel_id"] == replaced[pid]) feats.push_back(f);
        }
        std::vector<json> out;
        for (auto& f : feats) for (auto& r : outerRings(f["geometry"])) out.push_back(r);
        return out;
    };

    // Each cluster's lots, on the ground in feet (merged); a drawing with no lot outline gets a 40 ft diamond.
    auto groundLots = [&](const json& c) {
        PathsD parts;
        for (int i : c["members"]) {
            bool any = false;
            for (auto& r : lotRings(index[i])) {
                if (r.size() < 3) continue;
                PathD p;
                for (auto& q : r) { Pt f = feet(q[0], q[1]); p.push_back({f.first, f.second}); }
                parts.push_back(p);
                any = true;
            }
            if (!any) {
                Pt f = feet(index[i]["lonlat"][0], index[i]["lonlat"][1]);
                parts.push_back({{f.first + 40, f.second}, {f.first, f.second + 40}, {f.first - 40, f.second}, {f.first, f.second - 40}});
            }
        }
        return unionOf(parts);
    };
    auto toScreen = [&](const PathsD& g) {   // feet -> screen, outer rings only; the projection is linear, so shapes stay shapes
        PathsD out;
        for (auto& r : outers(g)) { PathD s; for (auto& q : r) s.push_back(scr(viewC({q.x, q.y}))); out.push_back(s); }
        return unionOf(out);
    };
    // screen area = ground area x (|det| of view C = 2 cos30 sin30) x K^2
    const double SCALE = 2 * c30 * s30 * K * K;
    std::vector<json> big;   // every cluster gets a dot (clusters.cpp leaves lone buildings out)
    for (auto& c : clusters) if (c["dot"]) big.push_back(c);
    std::map<int, PathsD> shapes, hit;   // shapes: what is drawn (lots + 50 ft); hit: the click area
    for (auto& c : big) {
        PathsD lots = groundLots(c);
        shapes[c["id"]] = toScreen(grow(lots, 50));
        double lo = 0, hi = 3000;   // grow until the area on screen reaches TARGET
        for (int k = 0; k < 40; k++) {
            double mid = (lo + hi) / 2;
            if (areaOf(grow(lots, mid)) * SCALE < TARGET) lo = mid; else hi = mid;
        }
        hit[c["id"]] = toScreen(grow(lots, hi));
    }
    // No overlaps: each click area keeps only its own Voronoi cell (the space nearer its cluster than any other).
    std::vector<double> areas;
    for (auto& c : big) {
        PointD me = centroid(shapes[c["id"]]);
        PathD cell = {{-1.0 * W, -1.0 * H}, {2.0 * W, -1.0 * H}, {2.0 * W, 2.0 * H}, {-1.0 * W, 2.0 * H}};
        for (auto& o : big) if (o["id"] != c["id"]) cell = keepNearer(cell, me, centroid(shapes[o["id"]]));
        hit[c["id"]] = Intersect(hit[c["id"]], PathsD{cell}, FillRule::NonZero, PRECISION);
        areas.push_back(std::round(areaOf(hit[c["id"]])));
    }
    if (!areas.empty())
        std::printf("hit areas px^2: min %.0f, max %.0f (target %g; clipped where neighbors are close)\n",
                    *std::min_element(areas.begin(), areas.end()), *std::max_element(areas.begin(), areas.end()), TARGET);

    std::string svg;
    // --- Water; the frame ends just below the city, but reaches the far shore of the water beside it (capped) ---
    json water = json::array();
    {
        std::stringstream paths(waterPaths);
        for (std::string p; std::getline(paths, p, ',');) {
            json file = json::parse(readFile(p));   // kept in a variable: a loop over part of a temporary reads freed memory
            for (auto& f : file["features"]) water.push_back(f);
        }
    }
    auto polysOf = [](const json& g) { return g["type"] == "Polygon" ? json::array({g["coordinates"]}) : g["coordinates"]; };
    double bottom = PAD + (Y1 - Y0) * K, deepest = bottom;
    for (auto& f : water)
        for (auto& poly : polysOf(f["geometry"]))
            for (auto& ring : poly)
                for (auto& q : ring) {
                    PointD p = fromLonLat(q);
                    if (PAD <= p.x && p.x <= W - PAD) deepest = std::max(deepest, p.y);
                }
    H = (int)std::min(deepest + 20, bottom + 0.3 * H);
    svg += "<g id='water'>";
    for (auto& f : water) {   // every ring of every polygon, so islands stay land (even-odd fill)
        std::string d;
        for (auto& poly : polysOf(f["geometry"]))
            for (auto& ring : poly) {
                std::string part;
                for (auto& q : ring) { PointD p = fromLonLat(q); part += (part.empty() ? "M" : " L") + f1(p.x) + "," + f1(p.y); }
                d += (d.empty() ? "" : " ") + part + "Z";
            }
        svg += "<path d='" + d + "' fill='#C9D7E3' fill-rule='evenodd'/>";
    }
    svg += "</g>";

    // --- Neighborhoods, lighter where no units were permitted; counts from the permit CSV, the same numbers as
    //     the page's right panel (the page sums parseInt(Units) per trimmed neighborhood name) ---
    std::map<std::string, std::pair<int, int>> nbCounts;   // name -> (units, permits)
    for (auto& r : readCsv(csvPath)) {
        std::string n = r.count("neighborhood") ? r["neighborhood"] : "";
        n.erase(0, n.find_first_not_of(" \t")); n.erase(n.find_last_not_of(" \t") + 1);
        if (n.empty()) n = "Unknown";
        int u = 0;
        try { u = (int)std::stod(r["Units"]); } catch (...) {}
        nbCounts[n].first += u; nbCounts[n].second += 1;
    }
    svg += "<g id='neighborhoods'>";
    for (auto& f : nb) {
        std::string name = f["properties"]["nhood_name"];
        for (auto& r : outerRings(f["geometry"])) {
            PathD p;
            for (auto& q : r) p.push_back(fromLonLat(q));
            svg += std::string("<polygon class='nb") + (nbCounts[name].first > 0 ? "" : " faded") + "' data-name=\"" + name +
                   "\" points='" + pointsText(p) + "'/>";
        }
    }
    svg += "</g>";

    // --- Permit dots: every drawing not in a cluster ---
    std::set<int> inBig;
    for (auto& c : big) for (int i : c["members"]) inBig.insert(i);
    svg += "<g id='permits'>";
    for (size_t i = 0; i < index.size(); i++) {
        if (inBig.count(i)) continue;
        PointD p = fromLonLat(index[i]["lonlat"]);
        svg += "<circle cx='" + f1(p.x) + "' cy='" + f1(p.y) + "' r='2.2' fill='" +
               (index[i]["kind"] == "renovation" ? "#E0A526" : "#6461AB") + "'/>";
    }
    svg += "</g>";

    // --- Clusters: click area, drawn area, unit tag ---
    // The tag is drawn in the drawings' isometric projection (x-axis east = screen right-down, y-axis south =
    // screen left-down). Options in order: its bottom-left corner on the outline's right-most point; its
    // bottom-right on the top-most point; then below: top-left on the bottom-most point; top-right on the
    // left-most point. The first that overlaps no other cluster's area or tag wins, else the least overlap.
    PathsD placedTags;
    for (auto& c : big) {
        int id = c["id"];
        PathD ring = largest(hit[id]);
        std::string digits = std::to_string(c["units"].get<int>());
        double tw = 7.2 * digits.size() + 7, th = 12;
        auto tagAt = [&](PointD org, double x0, double y0) {
            auto pt = [&](double u, double v) { return PointD{org.x + u * c30 - v * c30, org.y + u * s30 + v * s30}; };
            return PathD{pt(x0, y0), pt(x0 + tw, y0), pt(x0 + tw, y0 + th), pt(x0, y0 + th)};
        };
        auto byX = [](auto& a, auto& b) { return a.x < b.x; };
        auto byY = [](auto& a, auto& b) { return a.y < b.y; };
        struct Opt { PointD org; double x0, y0; };
        std::vector<Opt> opts = {{*std::max_element(ring.begin(), ring.end(), byX), 0, -th},
                                 {*std::min_element(ring.begin(), ring.end(), byY), -tw, -th},
                                 {*std::max_element(ring.begin(), ring.end(), byY), 0, 0},
                                 {*std::min_element(ring.begin(), ring.end(), byX), -tw, 0}};
        auto clash = [&](const PathD& tag) {
            double sum = 0;   // overlap with each other area / tag, one at a time (overlaps between them don't merge)
            for (auto& o : big) if (o["id"] != id) sum += areaOf(Intersect(PathsD{tag}, hit[o["id"].get<int>()], FillRule::NonZero, PRECISION));
            for (auto& t : placedTags) sum += areaOf(Intersect(PathsD{tag}, PathsD{t}, FillRule::NonZero, PRECISION));
            return sum;
        };
        size_t best = 0;
        double bestClash = 1e18;
        for (size_t k = 0; k < opts.size(); k++) {
            double s = clash(tagAt(opts[k].org, opts[k].x0, opts[k].y0));
            if (s == 0) { best = k; break; }
            if (s < bestClash) { bestClash = s; best = k; }
        }
        Opt o = opts[best];
        placedTags.push_back(tagAt(o.org, o.x0, o.y0));
        char m[160];
        std::snprintf(m, sizeof m, "matrix(%.4f %.4f %.4f %.4f %.1f %.1f)", c30, s30, -c30, s30, o.org.x, o.org.y);
        char tag[400];
        std::snprintf(tag, sizeof tag, "<g class='tag' transform='%s'><rect x='%.1f' y='%g' width='%.1f' height='%g'/>"
                      "<text x='%.1f' y='%g' text-anchor='middle'>%s</text></g>", m, o.x0, o.y0, tw, th, o.x0 + tw / 2, o.y0 + th - 2.3, digits.c_str());
        svg += "<g class='cl' data-id='" + std::to_string(id) + "'><polygon class='hit' points='" + pointsText(ring) +
               "'/><polygon class='area' points='" + pointsText(largest(shapes[id])) + "'/>" + tag + "</g>";
    }
    // No neighborhood name labels (removed 2026-10-22): the unit tag and the click-through view say enough.

    // --- The page's data: cluster centers, each cluster's view (caption and breadcrumb), neighborhood counts ---
    json centers = json::object(), views = json::object(), counts = json::object();
    std::set<std::string> clusterHoods;
    for (auto& c : big) {
        int id = c["id"];
        PointD ce = centroid(shapes[id]);
        centers[std::to_string(id)] = {std::round(ce.x * 10) / 10, std::round(ce.y * 10) / 10};
        for (auto& n : c["neighborhoods"]) clusterHoods.insert(n);
        char file[32];
        std::snprintf(file, sizeof file, "clusters/%02d.svg", id);
        if (!fs::exists(viewsDir + "/" + fs::path(file).filename().string())) continue;
        // the street most of the cluster's permits are on, e.g. "Holcomb St" (ties: the first one met)
        std::vector<std::pair<std::string, int>> streets;
        int permits = 0;
        for (int i : c["members"]) {
            std::string a = index[i]["address"];
            a = std::regex_replace(a, std::regex(R"(^\d+\s+)"), "");
            a.erase(0, a.find_first_not_of(" ")); a.erase(a.find_last_not_of(" ") + 1);
            a = titleCase(a);
            auto s = std::find_if(streets.begin(), streets.end(), [&](auto& p) { return p.first == a; });
            if (s == streets.end()) streets.push_back({a, 1}); else s->second++;
            permits += index[i]["n_permits"].get<int>();
        }
        auto top = std::max_element(streets.begin(), streets.end(), [](auto& a, auto& b) { return a.second < b.second; });
        views[std::to_string(id)] = {{"file", file}, {"hood", c["neighborhoods"][0]}, {"street", top->first},
                                     {"permits", permits}, {"units", c["units"]},
                                     {"focus", permitBox(viewsDir + "/" + fs::path(file).filename().string())}};
    }
    for (auto& f : nb) {
        std::string name = f["properties"]["nhood_name"];
        counts[name] = {nbCounts[name].first, nbCounts[name].second};
    }

    // --- Fill in the page ---
    std::string page = readFile(pagePath);
    std::vector<std::pair<std::string, std::string>> fill = {
        {"@@SVG_BODY@@", svg}, {"@@W@@", std::to_string(W)}, {"@@H@@", std::to_string(H)},
        {"@@CENTERS@@", centers.dump()}, {"@@VIEWS@@", views.dump()}, {"@@NB_COUNTS@@", counts.dump()},
        {"@@CLUSTER_HOODS@@", json(clusterHoods).dump()}};
    for (auto& [key, value] : fill)
        for (size_t p; (p = page.find(key)) != std::string::npos;) page.replace(p, key.size(), value);
    std::ofstream(outPath) << page;
    std::cout << "wrote " << outPath << "\n";
}
