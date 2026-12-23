// Step 1 of build.sh (C++ port of 1_index.py): index every true-north permit drawing: where it sits on the
// map, units, new or renovation.
//
// The C++ drew each drawing with --true-north, so a drawing only needs shifting (not turning) to sit on the
// map: its lot (pink, '#EBD5D3') in the drawing is matched to the same parcel projected here. Both are
// 1 px per foot in the same view, so a pure shift is exact.
//
// build: g++ -std=c++17 -O1 -I../massing index.cpp -o cache/index
// usage: cache/index <drawings dir (C++ --out)> <massing data dir> <C++ run log> <out drawings_index.json>
// Output: one entry per drawing, sorted by file path: svg, nbhd, parcel, composite, ox, oy (drawing pixel
// (px, py) -> map (px + ox, py + oy)), w, h, top (title band height), lonlat (lot center), units, kind,
// n_permits, address, lots (lot outlines, lon/lat rings).
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>
#include "nlohmann/json.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;
using Pt = std::pair<double, double>;
using Ring = std::vector<Pt>;

// 1. Same math as massing/parcel.h toFeet() and geometry.h project(): lon/lat -> feet -> 30 deg isometric.
//    One fixed origin for the whole city, so every map uses identical coordinates.
const double FT_PER_DEG_LAT = 364000, A = M_PI / 6, LON0 = -83.1, LAT0 = 42.36;
Pt toIso(Pt q) {
    double x = (q.first - LON0) * FT_PER_DEG_LAT * std::cos(LAT0 * M_PI / 180);   // feet east
    double y = (q.second - LAT0) * FT_PER_DEG_LAT;                                 // feet north
    return {(x - y) * std::cos(A), (x + y) * std::sin(A)};   // 1 px per foot, like the at-scale SVGs
}

struct Box { double x0, y0, x1, y1; };
Box bbox(const std::vector<Pt>& pts) {
    Box b{1e18, 1e18, -1e18, -1e18};
    for (auto& p : pts) {
        b.x0 = std::min(b.x0, p.first); b.y0 = std::min(b.y0, p.second);
        b.x1 = std::max(b.x1, p.first); b.y1 = std::max(b.y1, p.second);
    }
    return b;
}
Pt center(const std::vector<Pt>& pts) { Box b = bbox(pts); return {(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2}; }

std::vector<Pt> flat(const std::vector<Ring>& rings) {
    std::vector<Pt> out;
    for (auto& r : rings) out.insert(out.end(), r.begin(), r.end());
    return out;
}

std::string readFile(const std::string& path) {
    std::ifstream f(path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// The outer ring of each polygon in a GeoJSON geometry (Polygon or MultiPolygon).
std::vector<Ring> outerRings(const json& geom) {
    std::vector<Ring> out;
    auto ring = [](const json& r) { Ring o; for (auto& q : r) o.push_back({q[0], q[1]}); return o; };
    if (geom["type"] == "Polygon") out.push_back(ring(geom["coordinates"][0]));
    else for (auto& p : geom["coordinates"]) out.push_back(ring(p[0]));
    return out;
}

int main(int argc, char** argv) {
    if (argc < 5) { std::cerr << "usage: index <drawings dir> <massing data dir> <run log> <out json>\n"; return 1; }
    std::string drawingsDir = argv[1], dataDir = argv[2], runLog = argv[3], outPath = argv[4];

    // 2. Retired parcel IDs: the C++ drew the current parcel at the permit's location and logged which one
    //    ("row N: <id> ..." then "parcel ID retired; using current parcel <new>"); its outline is in
    //    <id>_nearby.json.
    std::map<std::string, std::string> replaced;
    {
        std::ifstream log(runLog);
        std::string line, lastId;
        std::regex rowLine(R"(^row \d+: (\S+))"), usingLine(R"(using current parcel (\S+))");
        std::smatch m;
        while (std::getline(log, line)) {
            if (std::regex_search(line, m, rowLine)) lastId = m[1];
            if (std::regex_search(line, m, usingLine)) replaced[lastId] = m[1];
        }
    }

    // A parcel's lot outline(s), lon/lat. Condo composites draw one lot per sibling parcel, so they anchor
    // on all siblings together.
    auto lotOutlines = [&](const std::string& pid, size_t nLots) {
        std::string sib = dataDir + "/" + pid.substr(0, pid.find('.')) + "_siblings.json";
        json feats;
        if (nLots > 1 && fs::exists(sib)) feats = json::parse(readFile(sib))["features"];
        else {
            feats = json::parse(readFile(dataDir + "/" + pid + ".json"))["features"];
            if (feats.empty() && replaced.count(pid)) {
                json nearby = json::parse(readFile(dataDir + "/" + pid + "_nearby.json")), kept = json::array();
                for (auto& f : nearby["features"])
                    if (f["properties"]["parcel_id"] == replaced[pid]) kept.push_back(f);
                feats = kept;
            }
        }
        std::vector<Ring> out;
        for (auto& f : feats) for (auto& r : outerRings(f["geometry"])) out.push_back(r);
        return out;
    };

    // 3. Every drawing, aligned: its lot polygon(s) in the SVG's pixels are matched to the same parcel(s)
    //    projected here.
    std::vector<std::string> files;
    for (auto& folder : fs::directory_iterator(drawingsDir)) {
        if (!folder.is_directory() || folder.path().filename() == "townhome_buildings") continue;   // the page doesn't use these
        for (auto& f : fs::directory_iterator(folder.path()))
            if (f.path().extension() == ".svg") files.push_back(f.path().string());
    }
    std::sort(files.begin(), files.end());   // a fixed order: cluster members are indexes into this list

    std::regex size(R"(width='([\d.]+)' height='([\d.]+)')");
    json drawings = json::array();
    for (auto& svg : files) {
        std::string text = readFile(svg);
        size_t a = text.find("<metadata>"), b = text.find("</metadata>");
        std::string metaText = text.substr(a + 10, b - a - 10);
        for (size_t p; (p = metaText.find("&quot;")) != std::string::npos;) metaText.replace(p, 6, "\"");
        json meta = json::parse(metaText);

        // Each lot polygon's points (plain string search: std::regex gives up on very long point lists).
        std::vector<Ring> lotsPx;
        const std::string lotTag = "<polygon fill='#EBD5D3'";
        for (size_t at = text.find(lotTag); at != std::string::npos; at = text.find(lotTag, at + 1)) {
            size_t start = text.find("points='", at) + 8, end = text.find('\'', start);
            Ring r;
            std::stringstream pts(text.substr(start, end - start));
            for (std::string q; pts >> q;) r.push_back({std::stod(q.substr(0, q.find(','))), std::stod(q.substr(q.find(',') + 1))});
            lotsPx.push_back(r);
        }
        std::string pid = meta["parcel"];
        std::vector<Ring> lotsLl = lotOutlines(pid, lotsPx.size());
        if (lotsLl.empty() || lotsPx.empty()) {
            std::cout << "SKIP drawing " << fs::path(svg).filename().string() << ": no lot to align\n";
            continue;
        }
        std::vector<Pt> proj;
        for (auto& q : flat(lotsLl)) proj.push_back(toIso(q));
        if (lotsPx.size() > 1 && lotsLl.size() == 1) {
            // Assembled site (the owner's neighboring parcels drawn as extra lots): align on the drawn lot that
            // is the permit's own parcel, the one whose size on screen best matches it.
            auto sizeOf = [](const std::vector<Pt>& pts) { Box b = bbox(pts); return Pt{b.x1 - b.x0, b.y1 - b.y0}; };
            Pt want = sizeOf(proj);
            auto miss = [&](const Ring& L) { Pt s = sizeOf(L); return std::abs(s.first - want.first) + std::abs(s.second - want.second); };
            lotsPx = {*std::min_element(lotsPx.begin(), lotsPx.end(), [&](auto& l, auto& r) { return miss(l) < miss(r); })};
        }
        Pt mapAt = center(proj), drawnAt = center(flat(lotsPx));
        std::smatch m;
        std::regex_search(text, m, size);
        double w = std::stod(m[1]), h = std::stod(m[2]);
        int redLines = 0;   // render.h: pad + title band (red lines only)
        for (size_t p = 0; (p = text.find("fill='#C8372D'", p)) != std::string::npos; p++) redLines++;
        double top = 12 + 14 + 11 * redLines;

        json lots = json::array();
        for (auto& r : lotsLl) { json ring = json::array(); for (auto& q : r) ring.push_back({q.first, q.second}); lots.push_back(ring); }
        Pt ll = center(flat(lotsLl));
        drawings.push_back({{"svg", svg}, {"nbhd", meta["neighborhood"]}, {"parcel", pid},
                            {"composite", meta["source"] == "composite"},
                            {"ox", mapAt.first - drawnAt.first}, {"oy", mapAt.second - drawnAt.second},
                            {"w", w}, {"h", h - top}, {"top", top}, {"lonlat", {ll.first, ll.second}},
                            {"units", meta.value("units_drawn", 1)}, {"kind", meta["kind"]},
                            {"n_permits", meta["permits"].size()},
                            {"address", meta["permits"].empty() ? "" : meta["permits"][0]["address"].get<std::string>()},
                            {"lots", lots}});
    }

    // 4. Like the page: a parcel with a composite drawing shows only the composite.
    std::vector<std::string> compositeParcels;
    for (auto& d : drawings) if (d["composite"]) compositeParcels.push_back(d["parcel"]);
    json kept = json::array();
    for (auto& d : drawings)
        if (d["composite"] || std::find(compositeParcels.begin(), compositeParcels.end(), d["parcel"]) == compositeParcels.end())
            kept.push_back(d);
    std::ofstream(outPath) << kept.dump(1);
    std::cout << kept.size() << " drawings indexed -> " << outPath << "\n";
}
