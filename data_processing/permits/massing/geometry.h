#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

struct Point2 { double x, y; };
struct Point3 { double x, y, z; };
using Polygon = std::vector<Point2>;   // ordered corners; ring NOT repeated at end

enum class BuildingType { SingleFamily, MultiFamily, Townhome, Unknown };

struct Prism {             // one extruded volume
    Polygon base;          // feet
    double height;         // feet
    int floorLines;        // 0 = none drawn
    bool context = false;  // true = a neighbor shown for context (drawn in light gray), not permitted
    double z0 = 0;         // bottom height in feet (a tree canopy floats above its trunk)
    char tree = 0;         // 0 = building; 'A' / 'B' / 'C' = a tree drawn in that style
    bool faded = false;    // a tree drawn at 40% opacity (it covers the building or a street name)
    bool renovation = false;   // work on an existing building (drawn amber instead of purple)
};

struct Massing { std::vector<Prism> volumes; };

struct UnitGroup { int count; int floors; };   // e.g. "(6) New 3 Story" -> {6, 3}

// One building from the city's footprint layer (data last edited 2020).
struct Building {
    Polygon outline;     // lon/lat degrees until converted
    bool accessory;      // bldgType "Accessory": garage, shed, etc. (the data doesn't say which)
    double stories;      // can be fractional, e.g. 1.5 for a house with a finished attic
    double heightFt;     // MEDIAN_HGT
};


const double PI = 3.14159265358979;

// 3D feet -> 2D isometric feet. Minus z because SVG's y-axis points down.
inline Point2 project(Point3 p) {
    const double angle = PI / 6;   // 30 degrees
    return { (p.x - p.y) * std::cos(angle), (p.x + p.y) * std::sin(angle) - p.z };
}

// Readable name for printing and file names.
inline std::string typeName(BuildingType t) {
    switch (t) {
        case BuildingType::SingleFamily: return "SingleFamily";
        case BuildingType::MultiFamily:  return "MultiFamily";
        case BuildingType::Townhome:     return "Townhome";
        case BuildingType::Unknown:      return "Unknown";
    }
    return "Unknown";
}

// Is point p inside the polygon? Walk the edges and count how many cross a ray going
// right from p; an odd count means inside.
inline bool insidePolygon(Point2 p, const Polygon& poly) {
    bool inside = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        Point2 a = poly[i], b = poly[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y))
            inside = !inside;
    }
    return inside;
}

// Average of the corners: a rough center, good enough to tell which lot a building sits on.
inline Point2 centerOf(const Polygon& poly) {
    Point2 c{0, 0};
    for (Point2 p : poly) { c.x += p.x; c.y += p.y; }
    return {c.x / poly.size(), c.y / poly.size()};
}

// Convex hull (Andrew's monotone chain): the smallest convex shape around all the points.
// Used for site outlines (many condo parcels) and building shadows.
inline Polygon convexHull(std::vector<Point2> pts) {
    std::sort(pts.begin(), pts.end(), [](Point2 a, Point2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    auto cross = [](Point2 o, Point2 a, Point2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    Polygon hull;
    for (int pass = 0; pass < 2; pass++) {   // lower half, then upper half
        size_t start = hull.size();
        for (Point2 p : pts) {
            while (hull.size() >= start + 2 && cross(hull[hull.size() - 2], hull.back(), p) <= 0) hull.pop_back();
            hull.push_back(p);
        }
        hull.pop_back();   // its last point is the next half's first
        std::reverse(pts.begin(), pts.end());
    }
    return hull;
}

// Shortest distance from point p to the segment a-b.
inline double pointSegmentDistance(Point2 p, Point2 a, Point2 b) {
    double dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
    double t = len2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0) : 0;
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}
