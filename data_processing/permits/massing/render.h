#pragma once
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include "geometry.h"

inline bool FINAL_STYLE = false;   // set by ./massing --final: polished drawings into final/
inline bool SCALED_ONLY = false;
inline std::string SCALED_ROOT = "final/to_scale/";   // where at-scale SVGs go (--out=DIR)   // set by --scaled: write only the at-scale SVGs (no fitted SVG/PNG)

const double CANVAS = 800;     // pixels, square
const double MARGIN = 0.15;    // 15% on each side

// One flat shape in the drawing: corners in projected feet, its SVG style, and any lines drawn
// on top of it (stored in pairs: start, end, start, end...). Floor lines ride on their wall,
// so anything drawn later in front of the wall covers them too.
struct Face {
    std::vector<Point2> pts; std::string style; std::vector<Point2> lines;
    int kind = 0;        // 0 = filled shape, 1 = open line (polyline), 2 = text label
    std::string text;    // kind 2: the label; pts[0] = where it sits, pts[1] = a point along its direction
    std::vector<std::vector<Point2>> holes;   // kind 0: holes cut out of the shape (written as one SVG path)
};

// A mark on the ground in feet, before projection: a filled shape, an open line, or a label.
// A label's pts are {anchor, anchor + 1 ft along the street, anchor + 1 ft across it}.
// kind 3 = a curb: pts {a, b}, a vertical strip from `z` (the lowered road) up to the ground.
struct Ground { std::string style; Polygon pts; int kind = 0; std::string text; double z = 0;
                std::vector<Polygon> holes;      // holes: cut out of a filled shape
                bool overLot = false; };         // drawn after the lots (a road that really runs into a lot)

const double LABEL_FONT_SIZE = 12;       // in the label's own text units
const double LABEL_FEET_PER_UNIT = 0.8775; // so letters are about 10.5 ft tall on the ground

// A label's footprint on the ground (feet): a rectangle around its text, for tree fading.
inline Polygon labelFootprint(const Ground& g) {
    Point2 a = g.pts[0];
    Point2 d = {g.pts[1].x - a.x, g.pts[1].y - a.y}, n = {g.pts[2].x - a.x, g.pts[2].y - a.y};
    double halfLen = g.text.size() * 0.6 * LABEL_FONT_SIZE * LABEL_FEET_PER_UNIT / 2;
    double halfH = 0.5 * LABEL_FONT_SIZE * LABEL_FEET_PER_UNIT;
    auto at = [&](double s, double t) { return Point2{a.x + d.x * s + n.x * t, a.y + d.y * s + n.y * t}; };
    return {at(-halfLen, -halfH), at(halfLen, -halfH), at(halfLen, halfH), at(-halfLen, halfH)};
}

const std::string LOT_STYLE  = "fill='#E6C8C8' stroke='black' stroke-width='2' stroke-dasharray='12,8'";
const std::string WALL_STYLE = "fill='#6461AB' stroke='white' stroke-width='1.5'";
const std::string ROOF_STYLE = "fill='#7D7AB9' stroke='white' stroke-width='1.5'";
// renovations (rehab, addition, change of use) in amber; new construction stays purple
const std::string RENO_WALL_STYLE = "fill='#E0A526' stroke='white' stroke-width='1.5'";
const std::string RENO_ROOF_STYLE = "fill='#EDC15A' stroke='white' stroke-width='1.5'";
const std::string CONTEXT_WALL_STYLE = "fill='#C4C3D3' stroke='white' stroke-width='1.5'";
const std::string CONTEXT_ROOF_STYLE = "fill='#DADAE6' stroke='white' stroke-width='1.5'";
// neighbors drawn at 40% where they would cover a street name or stand in front of the building
const std::string CONTEXT_WALL_FADED = "fill='#C4C3D3' fill-opacity='0.4' stroke='white' stroke-opacity='0.4' stroke-width='1.5'";
const std::string CONTEXT_ROOF_FADED = "fill='#DADAE6' fill-opacity='0.4' stroke='white' stroke-opacity='0.4' stroke-width='1.5'";
const std::string PAVED_STYLE = "fill='#CFCFCF' stroke='none'";
const std::string LINE_STYLE = "stroke='#A8A8A8' stroke-width='1.5'";

// Polished (--final) styles: softer lot line, building shadows.
const std::string FINAL_LOT_STYLE    = "fill='#EBD5D3' stroke='#8E86A3' stroke-width='1.2' stroke-dasharray='6,5'";
const std::string FINAL_LINE_STYLE   = "stroke='#B4B1CC' stroke-width='1'";
const std::string SHADOW_STYLE       = "fill='#3C3460' stroke='none'";   // drawn inside one translucent group


// Add a prism's faces: walls sorted back-to-front, then the roof last (painter's order).
// Tree styles (prototype). A: lollipop, thin trunk + round canopy. B: faceted canopy in greens.
// C: faceted canopy in the neighbors' gray-lilac. The canopy prism runs from z0 to height.
const std::string TRUNK_STYLE       = "fill='#8C7B6B' stroke='none'";
const std::string LOLLIPOP_STYLE    = "fill='#9DB38A' fill-opacity='0.95' stroke='none'";
const std::string LOLLIPOP_FADED    = "fill='#9DB38A' fill-opacity='0.4' stroke='none'";
const std::string TRUNK_FADED       = "fill='#8C7B6B' fill-opacity='0.4' stroke='none'";
const std::string TREE_SHADOW_STYLE = "fill='#3C3460' stroke='none' data-tree='1'";   // own group, fainter
const std::string TREE_B_WALL_STYLE = "fill='#7E9E6C' stroke='white' stroke-width='1'";
const std::string TREE_B_ROOF_STYLE = "fill='#A3BE8F' stroke='white' stroke-width='1'";
const std::string TREE_C_WALL_STYLE = "fill='#B9B8CB' stroke='white' stroke-width='1'";
const std::string TREE_C_ROOF_STYLE = "fill='#D6D5E2' stroke='white' stroke-width='1'";

inline void addPrism(std::vector<Face>& faces, const Prism& p);

// A tree: a thin trunk from the ground up to the canopy, then the canopy in the prism's style.
inline void addTree(std::vector<Face>& faces, const Prism& p) {
    Point2 c = centerOf(p.base);
    Point2 base = project({c.x, c.y, 0}), top = project({c.x, c.y, p.z0 + 2});
    faces.push_back({{{base.x - 0.5, base.y}, {base.x + 0.5, base.y}, {top.x + 0.5, top.y}, {top.x - 0.5, top.y}},
                     p.faded ? TRUNK_FADED : TRUNK_STYLE, {}});
    if (p.tree == 'A') {   // round canopy: a 16-sided ellipse around the canopy's middle
        double r = 0, mid = (p.z0 + p.height) / 2;
        for (Point2 q : p.base) r = std::max(r, std::hypot(q.x - c.x, q.y - c.y));
        Point2 m = project({c.x, c.y, mid});
        Face canopy{{}, p.faded ? LOLLIPOP_FADED : LOLLIPOP_STYLE, {}};
        for (int k = 0; k < 16; k++) {
            double a = 2 * PI * k / 16;
            canopy.pts.push_back({m.x + r * std::cos(a), m.y + 0.85 * r * std::sin(a)});
        }
        faces.push_back(canopy);
        return;
    }
    Prism canopy = p;   // faceted: the base polygon raised to z0..height, in green or gray-lilac
    canopy.tree = 0;
    canopy.floorLines = 0;
    std::string wall = p.tree == 'B' ? TREE_B_WALL_STYLE : TREE_C_WALL_STYLE;
    std::string roof = p.tree == 'B' ? TREE_B_ROOF_STYLE : TREE_C_ROOF_STYLE;
    size_t first = faces.size();
    addPrism(faces, canopy);
    for (size_t i = first; i < faces.size(); i++)   // recolor: walls, and the last face is the roof
        faces[i].style = (i + 1 == faces.size()) ? roof : wall;
}

inline void addPrism(std::vector<Face>& faces, const Prism& p) {
    if (p.tree) { addTree(faces, p); return; }
    std::vector<std::pair<double, Face>> walls;   // (depth key, face)
    size_t n = p.base.size();
    for (size_t i = 0; i < n; i++) {
        Point2 a = p.base[i], b = p.base[(i + 1) % n];
        Face f{{project({a.x, a.y, p.z0}), project({b.x, b.y, p.z0}),
                project({b.x, b.y, p.height}), project({a.x, a.y, p.height})},
               p.context ? (p.faded ? CONTEXT_WALL_FADED : CONTEXT_WALL_STYLE) : p.renovation ? RENO_WALL_STYLE : WALL_STYLE, {}};
        for (int k = 1; k < p.floorLines; k++) {   // one line where each floor meets the next
            double z = p.height * k / p.floorLines;
            f.lines.push_back(project({a.x, a.y, z}));
            f.lines.push_back(project({b.x, b.y, z}));
        }
        walls.push_back({a.x + a.y + b.x + b.y, f});   // bigger x+y = closer to viewer
    }
    std::sort(walls.begin(), walls.end(),
              [](const auto& l, const auto& r) { return l.first < r.first; });
    for (auto& w : walls) faces.push_back(w.second);

    Face roof{{}, p.context ? (p.faded ? CONTEXT_ROOF_FADED : CONTEXT_ROOF_STYLE) : p.renovation ? RENO_ROOF_STYLE : ROOF_STYLE, {}};
    for (Point2 c : p.base) roof.pts.push_back(project({c.x, c.y, p.height}));
    faces.push_back(roof);
}

// Shadows on the ground: each base swept toward the viewer's right by about a third of the
// building's height (+k in x, -k in y keeps x + y fixed, so the shadow slides sideways on screen).
inline void addShadows(std::vector<Face>& faces, const Massing& m) {
    for (auto& p : m.volumes) {
        double k = 0.35 * p.height;
        std::vector<Point2> pts = p.base;
        if (p.tree) {   // trees: a small soft shadow, about half the canopy, shifted only slightly
            Point2 c = centerOf(p.base);
            for (auto& q : pts) q = {c.x + (q.x - c.x) * 0.48, c.y + (q.y - c.y) * 0.48};
            k = 0.064 * p.height;
        }
        for (Point2 c : p.base) pts.push_back({c.x + k, c.y - k});
        Face shadow{{}, p.tree ? TREE_SHADOW_STYLE : SHADOW_STYLE, {}};
        for (Point2 c : convexHull(pts)) shadow.pts.push_back(project({c.x, c.y, 0}));
        faces.push_back(shadow);
    }
}

// Ground shapes first (lots, then paving), then prisms from farthest to nearest (by base center x+y).
// `under` (optional): ground shapes with their own styles, drawn first (streets, sidewalks...).
inline std::vector<Face> sceneFaces(const std::vector<Polygon>& lots, const std::vector<Polygon>& paved, Massing m,
                                    const std::vector<Ground>& under = {}) {
    std::vector<Face> faces;
    auto addGround = [&](const Ground& g) {
        Face ground{{}, g.style, {}};
        ground.kind = g.kind == 3 ? 0 : g.kind;   // a curb is drawn as a filled shape
        ground.text = g.text;
        if (g.kind == 3 && g.pts.size() >= 2)   // curb: road level up to ground level
            ground.pts = {project({g.pts[0].x, g.pts[0].y, g.z}), project({g.pts[1].x, g.pts[1].y, g.z}),
                          project({g.pts[1].x, g.pts[1].y, 0}), project({g.pts[0].x, g.pts[0].y, 0})};
        else
            for (Point2 c : g.pts) ground.pts.push_back(project({c.x, c.y, g.z}));
        for (auto& h : g.holes) {
            ground.holes.push_back({});
            for (Point2 c : h) ground.holes.back().push_back(project({c.x, c.y, g.z}));
        }
        faces.push_back(ground);
    };
    for (auto& g : under) if (!g.overLot) addGround(g);
    for (auto* group : {&lots, &paved})
        for (auto& poly : *group) {
            Face ground{{}, group == &lots ? (FINAL_STYLE ? FINAL_LOT_STYLE : LOT_STYLE) : PAVED_STYLE, {}};
            for (Point2 c : poly) ground.pts.push_back(project({c.x, c.y, 0}));
            faces.push_back(ground);
        }
    for (auto& g : under) if (g.overLot) addGround(g);   // roads that really run into a lot, on top of it
    // Trees over the permitted building or a street name are faded: test, on screen, whether the
    // canopy (center and 12 points around it) lands on the building's outline or a label.
    std::vector<Polygon> covers;   // screen outlines that trees shouldn't hide
    std::vector<Polygon> labels;   // just the street names (neighbors fade over these too)
    for (auto& p : m.volumes) {
        if (p.tree || p.context) continue;
        std::vector<Point2> pts;
        for (Point2 c : p.base) { pts.push_back(project({c.x, c.y, p.z0})); pts.push_back(project({c.x, c.y, p.height})); }
        covers.push_back(convexHull(pts));
    }
    for (auto& g : under)
        if (g.kind == 2 && g.pts.size() >= 3) {
            Polygon screen;
            for (Point2 c : labelFootprint(g)) screen.push_back(project({c.x, c.y, g.z}));
            covers.push_back(screen);
            labels.push_back(screen);
        }
    for (auto& p : m.volumes) {
        if (!p.tree) continue;
        Point2 c = centerOf(p.base);
        double r = std::hypot(p.base[0].x - c.x, p.base[0].y - c.y);
        Point2 mid = project({c.x, c.y, (p.z0 + p.height) / 2});
        for (int k = 0; k <= 12 && !p.faded; k++) {
            Point2 q = k == 12 ? mid : Point2{mid.x + r * std::cos(2 * PI * k / 12), mid.y + 0.85 * r * std::sin(2 * PI * k / 12)};
            for (auto& cover : covers) if (insidePolygon(q, cover)) { p.faded = true; break; }
        }
    }
    // Neighbor buildings fade the same way: if one covers a street name, or stands in front of
    // the permitted building (nearer the viewer: larger x + y) and overlaps it on screen.
    auto screenHull = [](const Prism& p) {
        std::vector<Point2> pts;
        for (Point2 c : p.base) { pts.push_back(project({c.x, c.y, p.z0})); pts.push_back(project({c.x, c.y, p.height})); }
        return convexHull(pts);
    };
    auto depth = [](const Prism& p) {
        double sum = 0;
        for (Point2 c : p.base) sum += c.x + c.y;
        return sum / p.base.size();
    };
    auto overlaps = [](const Polygon& a, const Polygon& b) {   // a corner of either inside the other
        for (Point2 q : a) if (insidePolygon(q, b)) return true;
        for (Point2 q : b) if (insidePolygon(q, a)) return true;
        return false;
    };
    for (auto& n : m.volumes) {
        if (!n.context || n.tree) continue;
        Polygon hull = screenHull(n);
        for (auto& l : labels) if (overlaps(hull, l)) n.faded = true;
        for (auto& b : m.volumes)
            if (!b.context && !b.tree && depth(n) > depth(b) && overlaps(hull, screenHull(b))) n.faded = true;
    }
    if (FINAL_STYLE) addShadows(faces, m);

    auto depthKey = [](const Prism& p) {
        double sum = 0;
        for (Point2 c : p.base) sum += c.x + c.y;
        return sum / p.base.size();
    };
    std::sort(m.volumes.begin(), m.volumes.end(),
              [&](const Prism& a, const Prism& b) { return depthKey(a) < depthKey(b); });
    for (auto& p : m.volumes) addPrism(faces, p);
    return faces;
}

// One lot, no paving: the per-permit drawings.
inline std::vector<Face> sceneFaces(const Polygon& lot, const Massing& m) { return sceneFaces({lot}, {}, m); }

// Stage 7: scale projected feet into pixels so the drawing fills the canvas minus margins.
inline void fitToCanvas(std::vector<Face>& faces) {
    double minX = 1e18, minY = 1e18, maxX = -1e18, maxY = -1e18;
    for (auto& f : faces)
        for (auto& q : f.pts) {
            minX = std::min(minX, q.x); maxX = std::max(maxX, q.x);
            minY = std::min(minY, q.y); maxY = std::max(maxY, q.y);
        }
    double usable = CANVAS * (1 - 2 * MARGIN);
    double scale = std::min(usable / (maxX - minX), usable / (maxY - minY));
    double offX = (CANVAS - (maxX - minX) * scale) / 2;   // center horizontally
    double offY = (CANVAS - (maxY - minY) * scale) / 2;   // center vertically
    for (auto& f : faces) {
        for (auto& q : f.pts)   { q.x = (q.x - minX) * scale + offX; q.y = (q.y - minY) * scale + offY; }
        for (auto& h : f.holes) for (auto& q : h) { q.x = (q.x - minX) * scale + offX; q.y = (q.y - minY) * scale + offY; }
        for (auto& q : f.lines) { q.x = (q.x - minX) * scale + offX; q.y = (q.y - minY) * scale + offY; }
    }
}

// Make text safe to put inside SVG (these characters have special meaning there).
inline std::string escapeXml(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '\'') out += "&apos;";
        else out += c;
    }
    return out;
}

// Write faces (already in pixels) as SVG shapes. Shadows share one translucent group, so
// overlapping shadows don't darken.
inline void writeFaces(std::ostream& svg, const std::vector<Face>& faces) {
    // Shadows share translucent groups so overlaps don't darken: buildings at 0.16, trees 15%
    // fainter (0.136).
    std::string group;   // style of the shadow group currently open, or "" if none
    for (auto& f : faces) {
        bool shadow = f.style == SHADOW_STYLE || f.style == TREE_SHADOW_STYLE;
        if (!group.empty() && (!shadow || f.style != group)) { svg << "  </g>\n"; group = ""; }
        if (shadow && group.empty()) {
            svg << "  <g opacity='" << (f.style == TREE_SHADOW_STYLE ? 0.136 : 0.16) << "'>\n";
            group = f.style;
        }
        if (f.kind == 2 && f.pts.size() >= 3) {
            // Label printed on the ground: map the text's own x/y axes onto the projected ground
            // directions (along the street, across it), so letters get the same isometric squash
            // as the lot. Kept readable: never right-to-left, never mirrored.
            Point2 along = {f.pts[1].x - f.pts[0].x, f.pts[1].y - f.pts[0].y};
            Point2 across = {f.pts[2].x - f.pts[0].x, f.pts[2].y - f.pts[0].y};
            if (along.x < 0) { along = {-along.x, -along.y}; across = {-across.x, -across.y}; }   // turn 180
            if (along.x * across.y - along.y * across.x < 0) across = {-across.x, -across.y};      // no mirror
            const double k = LABEL_FEET_PER_UNIT;
            svg << "  <text x='0' y='" << LABEL_FONT_SIZE * 0.35 << "' transform='matrix(" << along.x * k << " " << along.y * k
                << " " << across.x * k << " " << across.y * k << " " << f.pts[0].x << " " << f.pts[0].y << ")' "
                << f.style << ">" << escapeXml(f.text) << "</text>\n";
            continue;
        }
        if (f.kind == 0 && !f.holes.empty()) {   // a shape with holes: one path, even-odd rule cuts them out
            svg << "  <path " << f.style << " fill-rule='evenodd' stroke-linejoin='round' d='";
            auto ring = [&](const std::vector<Point2>& r) { svg << "M"; for (auto& q : r) svg << q.x << "," << q.y << " "; svg << "Z "; };
            ring(f.pts);
            for (auto& h : f.holes) ring(h);
            svg << "'/>\n";
        } else {
            svg << "  <" << (f.kind == 1 ? "polyline" : "polygon") << " " << f.style << " stroke-linejoin='round' points='";
            for (auto& q : f.pts) svg << q.x << "," << q.y << " ";
            svg << "'/>\n";
        }
        for (size_t i = 0; i + 1 < f.lines.size(); i += 2)
            svg << "  <line " << (FINAL_STYLE ? FINAL_LINE_STYLE : LINE_STYLE) << " x1='" << f.lines[i].x << "' y1='" << f.lines[i].y
                << "' x2='" << f.lines[i + 1].x << "' y2='" << f.lines[i + 1].y << "'/>\n";
    }
    if (!group.empty()) svg << "  </g>\n";
}

// The polished title lines: the address, then each "type  ·  units" part on its own line.
inline std::vector<std::string> titleLines(const std::vector<std::string>& essentials) {
    std::vector<std::string> lines;
    if (!essentials.empty()) lines.push_back(essentials[0]);
    for (size_t i = 1; i < essentials.size(); i++) {
        std::string rest = essentials[i], sep = "  ·  ";
        for (size_t cut; (cut = rest.find(sep)) != std::string::npos; rest = rest.substr(cut + sep.size()))
            lines.push_back(rest.substr(0, cut));
        lines.push_back(rest);
    }
    return lines;
}

const double TO_SCALE = 1.0;   // pixels per projected foot in the at-scale drawings

// At-scale copy of a polished drawing: every drawing uses 1 px per foot, so sizes compare
// directly. The canvas is the drawing's own size plus a small title band; it goes to
// final/to_scale/<name>.svg for the at-scale sheet.
inline void writeToScaleSvg(std::vector<Face> faces, const std::vector<std::string>& essentials,
                            const std::string& name, const std::string& parcelId, const std::string& metaJson = "") {
    double minX = 1e18, minY = 1e18, maxX = -1e18, maxY = -1e18;
    for (auto& f : faces)
        for (auto& q : f.pts) {
            minX = std::min(minX, q.x); maxX = std::max(maxX, q.x);
            minY = std::min(minY, q.y); maxY = std::max(maxY, q.y);
        }
    auto lines = titleLines(essentials);
    const double pad = 12, title = 14 + 11.0 * lines.size();   // title band grows with its lines
    double width = std::max((maxX - minX) * TO_SCALE + 2 * pad, 170.0);
    double height = (maxY - minY) * TO_SCALE + 2 * pad + title;
    double offX = (width - (maxX - minX) * TO_SCALE) / 2;
    for (auto& f : faces) {
        for (auto& q : f.pts)   { q.x = (q.x - minX) * TO_SCALE + offX; q.y = (q.y - minY) * TO_SCALE + pad + title; }
        for (auto& h : f.holes) for (auto& q : h) { q.x = (q.x - minX) * TO_SCALE + offX; q.y = (q.y - minY) * TO_SCALE + pad + title; }
        for (auto& q : f.lines) { q.x = (q.x - minX) * TO_SCALE + offX; q.y = (q.y - minY) * TO_SCALE + pad + title; }
    }
    std::string path = SCALED_ROOT + name + ".svg";
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream svg(path);
    svg << "<svg xmlns='http://www.w3.org/2000/svg' width='" << (int)width << "' height='" << (int)height << "'>\n";
    svg << "  <desc>parcel:" << parcelId << "</desc>\n";
    if (!metaJson.empty()) svg << "  <metadata>" << escapeXml(metaJson) << "</metadata>\n";   // for the web page
    writeFaces(svg, faces);
    for (size_t i = 0; i < lines.size(); i++)
        svg << "  <text x='" << pad << "' y='" << (i == 0 ? 16 : 18 + 11 * i) << "' font-family='Courier New, Courier, monospace' fill='#C8372D'"
            << (i == 0 ? " font-size='11' font-weight='bold'" : " font-size='9'") << ">" << escapeXml(lines[i]) << "</text>\n";
    svg << "</svg>\n";
}

// Stage 8: write the faces and label lines as SVG, convert to PNG with macOS Quick Look,
// then delete the SVG.
// In --final mode the labels are replaced by `essentials` (address, then type + units) in a
// title block, the file goes to final/ (SVG kept), an at-scale copy is written too, and the
// parcel ID is recorded inside the SVG so the sheets can drop parts of composite properties.
// `metaJson` (optional) goes in a <metadata> element for the web page: neighborhood, permits
// with their CSV units and the page's type bucket, source rule, new vs. renovation.
inline void writePng(std::vector<Face> faces, const std::vector<std::string>& labels,
                     const std::string& name, const std::vector<std::string>& essentials = {},
                     const std::string& parcelId = "", const std::string& metaJson = "") {
    if (FINAL_STYLE) writeToScaleSvg(faces, essentials, name, parcelId, metaJson);
    if (FINAL_STYLE && SCALED_ONLY) return;   // the at-scale sheet only needs that copy
    fitToCanvas(faces);
    std::string root = FINAL_STYLE ? "final/" : "out/";
    std::filesystem::create_directories(std::filesystem::path(root + name).parent_path());
    std::string svgPath = root + name + ".svg";
    {
        std::ofstream svg(svgPath);
        svg << "<svg xmlns='http://www.w3.org/2000/svg' width='" << CANVAS << "' height='" << CANVAS
            << "' style='background:white'>\n";
        if (FINAL_STYLE) svg << "  <desc>parcel:" << parcelId << "</desc>\n  <rect width='100%' height='100%' fill='white'/>\n";
        if (FINAL_STYLE && !metaJson.empty()) svg << "  <metadata>" << escapeXml(metaJson) << "</metadata>\n";
        writeFaces(svg, faces);
        if (FINAL_STYLE) {   // title block, top left, Courier New in red
            auto lines = titleLines(essentials);
            for (size_t i = 0; i < lines.size(); i++)
                svg << "  <text x='40' y='" << (i == 0 ? 56 : 66 + 24 * i) << "' font-family='Courier New, Courier, monospace' fill='#C8372D'"
                    << (i == 0 ? " font-size='26' font-weight='bold'" : " font-size='17'") << ">" << escapeXml(lines[i]) << "</text>\n";
        }
        for (size_t i = 0; !FINAL_STYLE && i < labels.size(); i++)   // top-left, one line every 20 px; stays inside the 120 px margin
            svg << "  <text x='24' y='" << 28 + 20 * i << "' font-family='Helvetica' font-size='14' xml:space='preserve'>"
                << escapeXml(labels[i]) << "</text>\n";
        svg << "</svg>\n";
    }   // closing the block closes the file before converting it
    std::string folder = std::filesystem::path(svgPath).parent_path().string();   // e.g. out/new_singlefamily
    std::system(("qlmanage -t -s 1600 -o '" + folder + "' '" + svgPath + "' >/dev/null 2>&1").c_str());
    std::rename((svgPath + ".png").c_str(), (root + name + ".png").c_str());
    if (!FINAL_STYLE) std::remove(svgPath.c_str());   // final/ keeps its SVGs for the vector sheets
}

// Read a whole file into a string.
inline std::string readFile(const std::string& path) {
    std::ifstream in(path);
    std::stringstream body;
    body << in.rdbuf();
    return body.str();
}

// The drawings for one sheet, largest unit count first. Each property counts once: when a
// property (parcel ID) has a composite drawing, its other drawings (single buildings, townhome
// rows) are left out, so no units are counted twice.
inline std::vector<std::string> sheetDrawings(const std::string& folder, bool toScale) {
    static const std::regex parcel(R"(<desc>parcel:([^<]*)</desc>)"), units(R"(>(\d+) units?<)");
    struct Entry { std::string path, parcel; int units; bool composite; };
    std::vector<Entry> all;
    std::set<std::string> compositeParcels;
    for (auto& e : std::filesystem::recursive_directory_iterator(folder)) {
        std::string path = e.path().string();
        if (e.path().extension() != ".svg" || e.path().filename().string().rfind("all_massings", 0) == 0) continue;
        if (!toScale && path.find("/to_scale/") != std::string::npos) continue;
        if (path.find("context_test") != std::string::npos) continue;   // test drawings stay off the sheets
        std::string text = readFile(path);
        std::smatch m;
        Entry entry{path, std::regex_search(text, m, parcel) ? m[1].str() : "", 0, path.find("composite/") != std::string::npos};
        if (std::regex_search(text, m, units)) entry.units = std::stoi(m[1].str());
        if (entry.composite) compositeParcels.insert(entry.parcel);
        all.push_back(entry);
    }
    std::vector<Entry> kept;
    for (auto& e : all)
        if (e.composite || !compositeParcels.count(e.parcel)) kept.push_back(e);
    std::sort(kept.begin(), kept.end(), [](const Entry& a, const Entry& b) {
        return a.units != b.units ? a.units > b.units : a.path < b.path;
    });
    std::vector<std::string> paths;
    int total = 0;
    for (auto& e : kept) { paths.push_back(e.path); total += e.units; }
    std::cout << "  " << paths.size() << " drawings (" << all.size() - kept.size() << " parts of composites left out), "
              << total << " units\n";
    return paths;
}

// Nest one SVG file at (x, y) with size w x h inside a sheet (pure vector).
inline void nestSvg(std::ostream& out, const std::string& path, double x, double y, double w, double h) {
    std::string svg = readFile(path);
    size_t open = svg.find('>');   // replace the file's own <svg ...> tag with a placed one
    out << "<svg x='" << x << "' y='" << y << "' width='" << w << "' height='" << h
        << "' viewBox='0 0 " << w << " " << h << "'>" << svg.substr(open + 1) << "\n";
}

// Two vector sheets, ordered by unit count (largest first), each property once:
//  final/all_massings.svg           every drawing fitted to the same 800 px cell, 12 columns
//  final/all_massings_to_scale.svg  every drawing at 1 px per foot, packed left to right in
//                                   rows ("shelves") on a square canvas
// Also writes final/sheet_order.txt (the fitted sheet's PNGs, in order) for tiling a PNG.
inline void writeSheet() {
    if (SCALED_ONLY) goto scaledSheet;   // --scaled: skip the fitted sheet
  {
    std::cout << "fitted sheet:\n";
    auto files = sheetDrawings("final", false);
    const int cols = 12, cell = (int)CANVAS;
    int rowsN = ((int)files.size() + cols - 1) / cols;
    {
        std::ofstream out("final/all_massings.svg"), order("final/sheet_order.txt");
        out << "<svg xmlns='http://www.w3.org/2000/svg' width='" << cols * cell << "' height='" << rowsN * cell << "'>\n";
        for (size_t i = 0; i < files.size(); i++) {
            nestSvg(out, files[i], (i % cols) * cell, (i / cols) * cell, cell, cell);
            order << files[i].substr(0, files[i].size() - 4) << ".png\n";
        }
        out << "</svg>\n";
    }
  }
scaledSheet:
    std::cout << "at-scale sheet:\n";
    auto scaled = sheetDrawings("final/to_scale", true);
    std::vector<std::pair<double, double>> sizes;   // each drawing's own width and height
    double area = 0;
    static const std::regex dims(R"(width='(\d+)' height='(\d+)')");
    for (auto& f : scaled) {
        std::smatch m;
        std::string head = readFile(f).substr(0, 200);
        std::regex_search(head, m, dims);
        sizes.push_back({std::stod(m[1].str()), std::stod(m[2].str())});
        area += sizes.back().first * sizes.back().second;
    }
    double side = std::sqrt(area) * 1.15, gap = 8;   // shelf width: about square overall
    for (auto& s : sizes) side = std::max(side, s.first + 2 * gap);
    double x = gap, y = gap, shelf = 0;
    std::vector<std::pair<double, double>> at;
    for (auto& s : sizes) {
        if (x + s.first + gap > side) { x = gap; y += shelf + gap; shelf = 0; }   // new shelf
        at.push_back({x, y});
        x += s.first + gap;
        shelf = std::max(shelf, s.second);
    }
    double canvas = std::max(side, y + shelf + gap);   // square, so Quick Look converts it whole
    std::ofstream out("final/all_massings_to_scale.svg");
    out << "<svg xmlns='http://www.w3.org/2000/svg' width='" << (int)canvas << "' height='" << (int)canvas << "'>\n"
        << "<rect width='100%' height='100%' fill='white'/>\n";
    for (size_t i = 0; i < scaled.size(); i++) nestSvg(out, scaled[i], at[i].first, at[i].second, sizes[i].first, sizes[i].second);
    out << "</svg>\n";
    std::cout << "  canvas " << (int)canvas << " x " << (int)canvas << " px -> final/all_massings_to_scale.svg\n";
}
