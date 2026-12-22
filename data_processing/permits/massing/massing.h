#pragma once
#include <algorithm>
#include <cmath>
#include <iostream>
#include "geometry.h"

const double STRIP_SHARE  = 0.20;   // open strip around the building = 20% of buildable area
const double TOWNHOME_GAP = 6.0;    // feet between townhome units
const double THIN_SHARE   = 0.25;   // ends thinner than 25% of the thickest cross-section get cut off

// Signed area by the shoelace formula: positive when corners run counter-clockwise.
inline double signedArea(const Polygon& p) {
    double sum = 0;
    for (size_t i = 0; i < p.size(); i++) {
        Point2 a = p[i], b = p[(i + 1) % p.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return sum / 2;
}

inline double area(const Polygon& p) { return std::fabs(signedArea(p)); }

// Slide every edge inward by d feet, then rebuild each corner where its two shifted edges meet.
inline Polygon insetPolygon(const Polygon& p, double d) {
    size_t n = p.size();
    double turn = signedArea(p) > 0 ? 1 : -1;   // which side is "inside" depends on winding
    std::vector<Point2> start(n), dir(n);        // each shifted edge as a point + direction
    for (size_t i = 0; i < n; i++) {
        Point2 a = p[i], b = p[(i + 1) % n];
        double len = std::hypot(b.x - a.x, b.y - a.y);
        dir[i] = {(b.x - a.x) / len, (b.y - a.y) / len};
        Point2 inward = {-dir[i].y * turn, dir[i].x * turn};
        start[i] = {a.x + inward.x * d, a.y + inward.y * d};
    }
    Polygon out;
    for (size_t i = 0; i < n; i++) {
        size_t prev = (i + n - 1) % n;
        double cross = dir[prev].x * dir[i].y - dir[prev].y * dir[i].x;
        if (std::fabs(cross) < 1e-9) { out.push_back(start[i]); continue; }   // straight corner
        // solve start[prev] + t*dir[prev] = start[i] + s*dir[i] for t
        double dx = start[i].x - start[prev].x, dy = start[i].y - start[prev].y;
        double t = (dx * dir[i].y - dy * dir[i].x) / cross;
        out.push_back({start[prev].x + dir[prev].x * t, start[prev].y + dir[prev].y * t});
    }
    return out;
}

// Area left after insetting by d. An inset deep enough to turn the shape inside out reverses its
// corner order (the signed area changes sign); that counts as nothing left.
inline double insetArea(const Polygon& poly, double d) {
    double before = signedArea(poly), after = signedArea(insetPolygon(poly, d));
    return (before > 0) == (after > 0) ? std::fabs(after) : 0;
}

// Find the even inset distance that leaves `target` square feet, by halving the search range.
inline double depthForArea(const Polygon& poly, double target) {
    double lo = 0, hi = 1;
    while (insetArea(poly, hi) > target && hi < 1000) hi *= 2;   // overshoot first
    for (int i = 0; i < 50; i++) {
        double mid = (lo + hi) / 2;
        if (insetArea(poly, mid) > target) lo = mid; else hi = mid;
    }
    return lo;
}

// The inset distance that leaves (1 - STRIP_SHARE) of the lot.
inline double stripDepth(const Polygon& lot) { return depthForArea(lot, area(lot) * (1 - STRIP_SHARE)); }

// A lot-aligned ruler: u runs along the longest edge, v across it. The min/max of
// every corner's (u, v) position give the shape's extent in each direction.
struct Frame { Point2 origin, u, v; double minU, maxU, minV, maxV; };

// Street centerlines near the lot being drawn (feet, same origin as the lot). renderPermit() fills it;
// lotFrame() uses it to choose the front. Empty = the old rule (the frame's starting end is the front).
inline std::vector<Polygon> FRONT_STREETS;

// Shortest distance from p to any street centerline in FRONT_STREETS.
inline double distToStreets(Point2 p) {
    double best = 1e18;
    for (auto& path : FRONT_STREETS)
        for (size_t i = 0; i + 1 < path.size(); i++) {
            Point2 a = path[i], b = path[i + 1];
            double dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
            double t = len2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0) : 0;
            best = std::min(best, std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy)));
        }
    return best;
}

inline Frame lotFrame(const Polygon& lot) {
    size_t n = lot.size(), best = 0;
    double bestLen = 0;
    for (size_t i = 0; i < n; i++) {
        Point2 a = lot[i], b = lot[(i + 1) % n];
        double len = std::hypot(b.x - a.x, b.y - a.y);
        if (len > bestLen) { bestLen = len; best = i; }
    }
    Point2 a = lot[best], b = lot[(best + 1) % n];
    Point2 u = {(b.x - a.x) / bestLen, (b.y - a.y) / bestLen};
    Frame f{a, u, {-u.y, u.x}, 1e18, -1e18, 1e18, -1e18};
    for (Point2 p : lot) {
        double du = (p.x - a.x) * f.u.x + (p.y - a.y) * f.u.y;   // distance along u
        double dv = (p.x - a.x) * f.v.x + (p.y - a.y) * f.v.y;   // distance along v
        f.minU = std::min(f.minU, du); f.maxU = std::max(f.maxU, du);
        f.minV = std::min(f.minV, dv); f.maxV = std::max(f.maxV, dv);
    }
    // The front is the short end nearer a street (minU is the front everywhere below). If the far end
    // is clearly nearer (by 10+ ft; corner lots stay as they are), turn the frame 180 degrees: a
    // rotation, never a mirror, so u and v both flip and every extent changes sign.
    if (!FRONT_STREETS.empty()) {
        double midV = (f.minV + f.maxV) / 2;
        auto endAt = [&](double du) { return Point2{a.x + f.u.x * du + f.v.x * midV, a.y + f.u.y * du + f.v.y * midV}; };
        if (distToStreets(endAt(f.maxU)) + 10 < distToStreets(endAt(f.minU))) {
            f.u = {-f.u.x, -f.u.y}; f.v = {-f.v.x, -f.v.y};
            double minU = -f.maxU, maxU = -f.minU, minV = -f.maxV, maxV = -f.minV;
            f.minU = minU; f.maxU = maxU; f.minV = minV; f.maxV = maxV;
        }
    }
    return f;
}

// Keep the part of a polygon on one side of a cut line (measured along `axis` from `o`).
// Walks each edge: keep corners on the good side, add a new corner where an edge crosses the cut.
inline Polygon clipHalf(const Polygon& poly, Point2 o, Point2 axis, double cut, bool keepAbove) {
    auto side = [&](Point2 p) {
        double s = (p.x - o.x) * axis.x + (p.y - o.y) * axis.y - cut;
        return keepAbove ? s : -s;
    };
    Polygon out;
    for (size_t i = 0; i < poly.size(); i++) {
        Point2 a = poly[i], b = poly[(i + 1) % poly.size()];
        double sa = side(a), sb = side(b);
        if (sa >= 0) out.push_back(a);
        if ((sa >= 0) != (sb >= 0)) {
            double t = sa / (sa - sb);
            out.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t});
        }
    }
    return out;
}

// How thick a polygon is along the line where (distance along `axis`) == c:
// find where its edges cross that line, sort the crossings, and add up the inside stretches.
inline double thicknessAt(const Polygon& poly, Point2 o, Point2 axis, double c) {
    Point2 across = {-axis.y, axis.x};
    std::vector<double> hits;
    for (size_t i = 0; i < poly.size(); i++) {
        Point2 a = poly[i], b = poly[(i + 1) % poly.size()];
        double sa = (a.x - o.x) * axis.x + (a.y - o.y) * axis.y - c;
        double sb = (b.x - o.x) * axis.x + (b.y - o.y) * axis.y - c;
        if ((sa < 0) != (sb < 0)) {
            double t = sa / (sa - sb);
            Point2 hit = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
            hits.push_back((hit.x - o.x) * across.x + (hit.y - o.y) * across.y);
        }
    }
    std::sort(hits.begin(), hits.end());
    double sum = 0;
    for (size_t i = 0; i + 1 < hits.size(); i += 2) sum += hits[i + 1] - hits[i];   // in, out, in, out...
    return sum;
}

// Cut off thin ends along one direction: measure thickness every foot, keep the longest
// unbroken run of slices at least THIN_SHARE of the thickest one, and clip to that run.
inline Polygon pruneThinEnds(const Polygon& poly, Point2 o, Point2 axis) {
    double lo = 1e18, hi = -1e18;
    for (Point2 p : poly) {
        double d = (p.x - o.x) * axis.x + (p.y - o.y) * axis.y;
        lo = std::min(lo, d); hi = std::max(hi, d);
    }
    std::vector<double> pos, thick;   // slice centers and their thickness
    for (double c = lo + 0.5; c < hi; c += 1.0) { pos.push_back(c); thick.push_back(thicknessAt(poly, o, axis, c)); }
    if (pos.empty()) return poly;
    double maxThick = *std::max_element(thick.begin(), thick.end());

    size_t bestStart = 0, bestLen = 0, runStart = 0;
    for (size_t i = 0; i <= thick.size(); i++) {
        bool thickEnough = i < thick.size() && thick[i] >= THIN_SHARE * maxThick;
        if (!thickEnough) {   // a run just ended (or never started)
            if (i - runStart > bestLen) { bestLen = i - runStart; bestStart = runStart; }
            runStart = i + 1;
        }
    }
    if (bestLen == 0) return poly;
    Polygon out = clipHalf(poly, o, axis, pos[bestStart] - 0.5, true);
    return clipHalf(out, o, axis, pos[bestStart + bestLen - 1] + 0.5, false);
}

// The building's ground shape, plus the in-between steps kept for reporting.
struct Footprint {
    Polygon buildable;   // lot with thin ends pruned off
    double depth;        // even inset distance, feet
    Polygon shape;       // buildable shape after the inset; what gets extruded
};

// Prune thin ends of the lot first (in both lot directions), then inset evenly so the strip
// is STRIP_SHARE of what's left. Pruning first matters: insetting a strip thinner than twice
// the depth turns it inside out.
inline Footprint planFootprint(const Polygon& lot) {
    Frame f = lotFrame(lot);
    Polygon buildable = pruneThinEnds(lot, f.origin, f.u);
    buildable = pruneThinEnds(buildable, f.origin, f.v);
    double depth = stripDepth(buildable);
    return {buildable, depth, insetPolygon(buildable, depth)};
}

// Stage 5: footprint + type -> prisms. The type decides how the footprint is split.
inline Massing buildMassing(const Polygon& footprint, BuildingType type, int floors, int units) {
    double height = 12.0 * floors;

    Massing m;
    switch (type) {
        case BuildingType::Townhome: {
            // n slices along the footprint's longer direction, with gaps between them
            Frame f = lotFrame(footprint);
            bool alongU = (f.maxU - f.minU) >= (f.maxV - f.minV);
            Point2 axis = alongU ? f.u : f.v;
            double lo = alongU ? f.minU : f.minV, hi = alongU ? f.maxU : f.maxV;

            int n = std::max(units, 1);
            double unitW = (hi - lo - TOWNHOME_GAP * (n - 1)) / n;
            if (unitW <= 0) {
                std::cerr << "  warning: " << n << " units don't fit; drawing 1\n";
                n = 1; unitW = hi - lo;
            }
            for (int i = 0; i < n; i++) {
                double s = lo + i * (unitW + TOWNHOME_GAP);
                Polygon slice = clipHalf(footprint, f.origin, axis, s, true);
                slice = clipHalf(slice, f.origin, axis, s + unitW, false);
                if (slice.size() >= 3) m.volumes.push_back({slice, height, floors});
            }
            break;
        }
        case BuildingType::MultiFamily:
        case BuildingType::SingleFamily:
        case BuildingType::Unknown:
            m.volumes.push_back({footprint, height, floors});
            break;
    }
    return m;
}

// Index of the largest non-accessory building (the house itself), or -1 if there is none.
inline int mainBuilding(const std::vector<Building>& b) {
    int best = -1;
    for (int i = 0; i < (int)b.size(); i++)
        if (!b[i].accessory && (best < 0 || area(b[i].outline) > area(b[best].outline))) best = i;
    return best;
}

// Existing-building branch: the main building rises to the permit's floors (12 ft each, with floor
// lines); accessory buildings keep their measured height (10 ft if missing) and get no floor lines.
// Outlines must already be in feet.
inline Massing existingMassing(const std::vector<Building>& b, int mainIdx, int floors) {
    Massing m;
    for (int i = 0; i < (int)b.size(); i++) {
        if (i == mainIdx) m.volumes.push_back({b[i].outline, 12.0 * floors, floors});
        else if (b[i].accessory)
            m.volumes.push_back({b[i].outline, b[i].heightFt > 0 ? b[i].heightFt : 10.0, 0});
    }
    return m;
}

const double FRONT_SETBACK_SHARE = 0.20;   // of lot depth
const double SIDE_SETBACK_SHARE  = 0.15;   // of lot width, each side
const double END_CLEARANCE      = 5.0;    // feet kept clear at each end when a building is shortened to fit

// Stated-dimensions branch: a width x length rectangle placed on the lot. The lot's short end at
// the start of its long axis counts as the front (no street data; most lots are rectangles).
// Setback 20% of depth from the front, 15% of width each side, centered, running back by `length`.
// If it doesn't fit: shrink the setbacks, then the house, and warn; never draw past the lot line. A house
// (or townhome row) longer than the lot is shortened to leave END_CLEARANCE at each end.
inline Polygon placeHouse(const Polygon& lot, double width, double length) {
    Frame f = lotFrame(lot);
    double lotDepth = f.maxU - f.minU, lotWidth = f.maxV - f.minV;

    if (width > lotWidth) {
        std::cerr << "  warning: house " << width << " ft wide on a " << (int)lotWidth << " ft lot; narrowing\n";
        width = lotWidth;
    }
    if (width > lotWidth * (1 - 2 * SIDE_SETBACK_SHARE))
        std::cerr << "  warning: side setbacks reduced to " << (lotWidth - width) / 2 << " ft\n";

    double front = lotDepth * FRONT_SETBACK_SHARE;
    if (length > lotDepth - 2 * END_CLEARANCE) {   // too long: shorten, keeping a little clear at each end
        std::cerr << "  warning: house " << length << " ft long on a " << (int)lotDepth << " ft lot; shortening\n";
        length = std::max(lotDepth - 2 * END_CLEARANCE, lotDepth / 2);
        front = (lotDepth - length) / 2;
    }
    if (front + length > lotDepth) {
        front = lotDepth - length;
        std::cerr << "  warning: front setback reduced to " << front << " ft\n";
    }
    double centerV = (f.minV + f.maxV) / 2;
    double u0 = f.minU + front, v0 = centerV - width / 2;
    Polygon house;   // 4 corners: lot frame (u along depth, v across) -> plain x/y feet
    for (auto [u, v] : {std::pair{u0, v0}, {u0 + length, v0}, {u0 + length, v0 + width}, {u0, v0 + width}})
        house.push_back({f.origin.x + f.u.x * u + f.v.x * v, f.origin.y + f.u.y * u + f.v.y * v});
    return house;
}

// Stated-square-feet branch: turn an area per floor into a rectangle about twice as long as wide
// (width = sqrt(area / 2)), but never wider than the lot minus its side setbacks; then place it
// exactly like stated dimensions.
inline Polygon placeHouseByArea(const Polygon& lot, double areaPerFloor) {
    Frame f = lotFrame(lot);
    double maxWidth = (f.maxV - f.minV) * (1 - 2 * SIDE_SETBACK_SHARE);
    double width = std::min(std::sqrt(areaPerFloor / 2), maxWidth);
    return placeHouse(lot, width, areaPerFloor / width);
}

const double GARAGE_HEIGHT = 10.0;        // feet; about the median of the city's accessory buildings

// Detached garage stated in the permit: a width x length rectangle at the rear of the lot
// (the end opposite placeHouse()'s front), 5% of lot depth from the back, centered across the lot.
inline Polygon placeGarage(const Polygon& lot, double width, double length) {
    Frame f = lotFrame(lot);
    double lotWidth = f.maxV - f.minV;
    width = std::min(width, lotWidth);
    double u1 = f.maxU - (f.maxU - f.minU) * 0.05, u0 = u1 - length;
    double v0 = (f.minV + f.maxV) / 2 - width / 2;
    Polygon g;
    for (auto [u, v] : {std::pair{u0, v0}, {u1, v0}, {u1, v0 + width}, {u0, v0 + width}})
        g.push_back({f.origin.x + f.u.x * u + f.v.x * v, f.origin.y + f.u.y * u + f.v.y * v});
    return g;
}

const double MAX_LOT_COVERAGE = 0.40;   // an estimated footprint may cover at most 40% of the lot

// Typical total square feet per unit, used when a new building states no size.
//   SingleFamily 1,400: median of 43 one-unit permits that state a size.
//   MultiFamily    900: gross (footprint x stories) per unit of Detroit's existing apartment
//                       buildings with 10+ units (1,655 buildings: median 876; built 1960-99: 944).
inline double estSqftPerUnit(BuildingType t) {
    return t == BuildingType::MultiFamily ? 900 : 1400;
}

// Estimated-size branch (new building, no size stated): sq ft per unit x units, split across
// floors, capped at 40% lot coverage, then shaped and placed like stated square feet.
inline Polygon placeHouseEstimated(const Polygon& lot, BuildingType type, int units, int floors) {
    double perFloor = estSqftPerUnit(type) * units / floors;
    double cap = area(lot) * MAX_LOT_COVERAGE;
    if (perFloor > cap) {
        std::cerr << "  warning: estimated " << (int)perFloor << " sq ft per floor covers over 40% of the lot; capping at "
                  << (int)cap << "\n";
        perFloor = cap;
    }
    return placeHouseByArea(lot, perFloor);
}

const double MF_MAX_COVERAGE = 0.90;   // only reached when needed; dense downtown sites need 80%+
const double MF_MIN_SETBACK  = 5.0;    // feet; normal closest approach to the lot line
const double MF_DENSE_SETBACK = 2.0;   // feet; allowed only when the building needs it to fit
const double MF_JOG_SHARE    = 0.02;   // corners worth less than 2% of the footprint get smoothed away

// Remove small jogs: repeatedly drop the corner whose removal changes the area least (the
// triangle it makes with its two neighbors), while that change is under `share` of the total.
// Small notches and steps vanish; real wings (much more than 2%) stay.
inline Polygon smoothJogs(Polygon poly, double share) {
    double limit = area(poly) * share;
    while (poly.size() > 4) {
        size_t n = poly.size(), best = 0;
        double bestArea = 1e18;
        for (size_t i = 0; i < n; i++) {
            Polygon tri = {poly[(i + n - 1) % n], poly[i], poly[(i + 1) % n]};
            if (area(tri) < bestArea) { bestArea = area(tri); best = i; }
        }
        if (bestArea >= limit) break;
        poly.erase(poly.begin() + best);
    }
    return poly;
}
const double MF_BAR_DEPTH    = 64.0;   // feet; a double-loaded corridor block (two ~28 ft units + hall)
// Low-rise apartments (2 floors or fewer) are walk-ups, not corridor blocks: a shallow row with its
// long side on the street, close to the sidewalk (North End check, 2026-12-17: the developer's
// rendering shows 10-unit 2-story buildings as rows along Smith St, not deep boxes mid-lot).
const int    MF_ROW_MAX_FLOORS = 2;
const double MF_ROW_DEPTH    = 38.0;   // feet; one apartment deep (an estimate, not measured)
const double MF_ROW_FRONT    = 10.0;   // feet from the street end of the lot
inline bool isLowRise(int floors) { return floors <= MF_ROW_MAX_FLOORS; }
inline double apartmentBarDepth(int floors) { return isLowRise(floors) ? MF_ROW_DEPTH : MF_BAR_DEPTH; }

// Multi-family branch, two shapes:
//  1. Bar: a 64 ft deep block (narrower if the lot is), length = perFloor / depth, placed like a
//     house (front setback 20% of depth, centered). Used when it fits: all 4 corners inside the lot
//     (slanted lots like 5850 Michigan can push a corner out).
//  2. Fill: otherwise follow the lot's shape: prune thin ends, inset evenly until one floor has
//     perFloor sq ft (5 ft from the lot line, down to 2 ft only if needed), then smooth small jogs.
// Either way, at most 90% of the lot; warns when a limit wins. `shapeName` reports which was used.
inline Polygon apartmentFootprint(const Polygon& lot, double perFloor, std::string& shapeName, int floors) {
    double cap = area(lot) * MF_MAX_COVERAGE;
    if (perFloor > cap) {
        std::cerr << "  warning: " << (int)perFloor << " sq ft per floor would cover "
                  << (int)(100 * perFloor / area(lot)) << "% of the lot; capping at 90%\n";
        perFloor = cap;
    }

    Frame f = lotFrame(lot);
    double lotDepth = f.maxU - f.minU, lotWidth = f.maxV - f.minV;
    //  0. Row (2 floors or fewer): 38 ft deep, long side across the lot (along the street), 10 ft from the
    //     street end, centered. Used when it fits; a lot too narrow for it falls through to the bar.
    if (isLowRise(floors)) {
        double rowLength = perFloor / MF_ROW_DEPTH;
        if (rowLength <= lotWidth - 2 * MF_MIN_SETBACK && MF_ROW_FRONT + MF_ROW_DEPTH <= lotDepth - MF_MIN_SETBACK) {
            double u0 = f.minU + MF_ROW_FRONT, v0 = (f.minV + f.maxV) / 2 - rowLength / 2;
            Polygon row;
            for (auto [u, v] : {std::pair{u0, v0}, {u0 + MF_ROW_DEPTH, v0}, {u0 + MF_ROW_DEPTH, v0 + rowLength}, {u0, v0 + rowLength}})
                row.push_back({f.origin.x + f.u.x * u + f.v.x * v, f.origin.y + f.u.y * u + f.v.y * v});
            bool fits = true;
            for (Point2 c : row) fits = fits && insidePolygon(c, lot);
            if (fits) { shapeName = "row"; return row; }
        }
    }
    double barWidth = std::min({MF_BAR_DEPTH, lotWidth * (1 - 2 * SIDE_SETBACK_SHARE), std::sqrt(perFloor)});
    double barLength = perFloor / barWidth;
    if (barLength <= lotDepth * (1 - FRONT_SETBACK_SHARE) - MF_MIN_SETBACK) {
        Polygon bar = placeHouse(lot, barWidth, barLength);
        bool fits = true;
        for (Point2 c : bar) fits = fits && insidePolygon(c, lot);
        if (fits) { shapeName = "bar"; return bar; }
    }

    shapeName = "lot fill";
    Polygon buildable = pruneThinEnds(lot, f.origin, f.u);
    buildable = pruneThinEnds(buildable, f.origin, f.v);
    double depth = depthForArea(buildable, perFloor);
    if (depth < MF_MIN_SETBACK) {
        std::cerr << "  note: needs a " << depth << " ft setback (dense site); allowing down to 2 ft\n";
        depth = std::max(depth, MF_DENSE_SETBACK);
    }
    return smoothJogs(insetPolygon(buildable, depth), MF_JOG_SHARE);
}

const double TOWNHOME_UNIT_WIDTH = 20.0;   // feet; median width of 36 new houses with stated dimensions
const double TOWNHOME_UNIT_DEPTH = 43.0;   // feet; width / 0.46 (median width:length of the same permits)

// Townhome branch: units share walls, side by side with no gaps, one row per permit.
// One unit is placed like a house (20 ft facing the street); a row runs along the lot's long axis
// (the row's 43 ft depth across the lot). The placed rectangle is cut into equal slices, one per
// unit, each as tall as its group's floors; if the lot forced the row shorter, slices shrink too.
inline Massing townhomeRow(const Polygon& lot, const std::vector<UnitGroup>& groups) {
    std::vector<int> unitFloors;   // one entry per unit, in order
    for (auto& g : groups) for (int i = 0; i < g.count; i++) unitFloors.push_back(g.floors);
    int n = (int)unitFloors.size();

    Polygon row = n == 1 ? placeHouse(lot, TOWNHOME_UNIT_WIDTH, TOWNHOME_UNIT_DEPTH)
                         : placeHouse(lot, TOWNHOME_UNIT_DEPTH, n * TOWNHOME_UNIT_WIDTH);
    // row corners: 0 -> 1 runs along the row's length, 0 -> 3 across it
    auto lerp = [](Point2 a, Point2 b, double t) { return Point2{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; };
    Massing m;
    for (int i = 0; i < n; i++) {
        double t0 = (double)i / n, t1 = (double)(i + 1) / n;
        Polygon unit = {lerp(row[0], row[1], t0), lerp(row[0], row[1], t1),
                        lerp(row[3], row[2], t1), lerp(row[3], row[2], t0)};
        m.volumes.push_back({unit, 12.0 * unitFloors[i], unitFloors[i]});
    }
    return m;
}

// Turn the whole scene so every lot sits the same way on the page: the lot's long axis runs along x,
// and its front lands nearest the viewer (largest x + y). The front is whichever short end the
// main building sits closer to (`mainCenter`), since houses sit near the street.
// Both cases are pure rotations of the lot frame, never mirrors:
//   front at minU: x = maxU - u, y = maxV - v   (a 180-degree turn)
//   front at maxU: x = u - minU, y = v - minV   (no turn)
// `extras` (optional) are more ground shapes that must turn the same way.
// --true-north: skip the turn, so drawings keep the city's own orientation and can be laid side by side
// on a map (tools/citymap). The site's cards always turn.
inline bool TRUE_NORTH = false;

inline void orientToViewer(Polygon& lot, Massing& m, Point2 mainCenter, std::vector<Polygon>* extras = nullptr) {
    if (TRUE_NORTH) return;
    Frame f = lotFrame(lot);
    auto uOf = [&](Point2 p) { return (p.x - f.origin.x) * f.u.x + (p.y - f.origin.y) * f.u.y; };
    auto vOf = [&](Point2 p) { return (p.x - f.origin.x) * f.v.x + (p.y - f.origin.y) * f.v.y; };
    bool frontAtMinU = uOf(mainCenter) <= (f.minU + f.maxU) / 2;
    auto turn = [&](Point2& p) {
        double u = uOf(p), v = vOf(p);
        p = frontAtMinU ? Point2{f.maxU - u, f.maxV - v} : Point2{u - f.minU, v - f.minV};
    };
    for (auto& p : lot) turn(p);
    for (auto& prism : m.volumes)
        for (auto& p : prism.base) turn(p);
    if (extras)   // other ground shapes (sibling parcels, parking) turn with the lot
        for (auto& poly : *extras)
            for (auto& p : poly) turn(p);
}

// Floor area of one level: the sum of every volume's footprint.
inline double perFloorArea(const Massing& m) {
    double sum = 0;
    for (auto& p : m.volumes) sum += area(p.base);
    return sum;
}
