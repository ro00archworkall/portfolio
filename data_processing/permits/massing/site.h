#pragma once
#include <algorithm>
#include <functional>
#include <map>
#include <iostream>
#include <string>
#include <vector>
#include "massing.h"

// Shared sites: several permits on one parcel, drawn together in one composite.

// One building to place on a shared site: a rectangle `length` long (parallel to the street) and
// `depth` deep, cut along its length into one slice per entry of `sliceFloors` (a townhome row has
// one slice per unit; an apartment bar has a single slice).
struct SiteItem { std::string name; double length, depth; std::vector<int> sliceFloors; };

const double SITE_EDGE  = 20.0;   // feet from the lot line to any building
const double SITE_GAP   = 40.0;   // feet between buildings in the same row
const double SITE_AISLE = 60.0;   // feet between rows: a drive aisle with a parking row on each side

// Rectangle given as u and v ranges in a lot frame -> 4 corners in plain x/y feet.
inline Polygon rectInFrame(const Frame& f, double u0, double u1, double v0, double v1) {
    auto at = [&](double u, double v) {
        return Point2{f.origin.x + f.u.x * u + f.v.x * v, f.origin.y + f.u.y * u + f.v.y * v};
    };
    return {at(u0, v0), at(u1, v0), at(u1, v1), at(u0, v1)};
}

// A lot ruler laid along edge i (corner i to corner i+1): u runs along that edge, v points into the
// lot, so v = 0 is the edge itself. Extents cover every corner, like lotFrame().
inline Frame frameAlongEdge(const Polygon& lot, size_t i) {
    Point2 a = lot[i], b = lot[(i + 1) % lot.size()];
    double len = std::hypot(b.x - a.x, b.y - a.y);
    Point2 u = {(b.x - a.x) / len, (b.y - a.y) / len}, v = {-u.y, u.x};
    Point2 c = centerOf(lot);
    if ((c.x - a.x) * v.x + (c.y - a.y) * v.y < 0) v = {-v.x, -v.y};   // point v into the lot
    Frame f{a, u, v, 1e18, -1e18, 1e18, -1e18};
    for (Point2 p : lot) {
        double du = (p.x - a.x) * u.x + (p.y - a.y) * u.y, dv = (p.x - a.x) * v.x + (p.y - a.y) * v.y;
        f.minU = std::min(f.minU, du); f.maxU = std::max(f.maxU, du);
        f.minV = std::min(f.minV, dv); f.maxV = std::max(f.maxV, dv);
    }
    return f;
}

// Trim a shape to the lot: cut it against each lot edge, keeping the inside. Exact for convex
// lots (most are); on a lot with inward corners it keeps a little too much.
inline Polygon clipToLot(Polygon poly, const Polygon& lot) {
    double turn = signedArea(lot) > 0 ? 1 : -1;   // which side of each edge is inside
    for (size_t i = 0; i < lot.size() && poly.size() >= 3; i++) {
        Point2 a = lot[i], b = lot[(i + 1) % lot.size()];
        double len = std::hypot(b.x - a.x, b.y - a.y);
        Point2 inward = {-(b.y - a.y) / len * turn, (b.x - a.x) / len * turn};
        poly = clipHalf(poly, a, inward, 0, true);
    }
    return poly;
}

// Garden-apartment layout: fill an area in rows ("bands"). Rows run along the area's longer
// direction; items go along a row in the order given, 30 ft apart; when a row is full, a 60 ft
// drive with parking (returned in `paved`) separates it from the next row. `edge` feet from every
// side of the area. An item whose corners would leave the area slides 5 ft along the row and
// tries again (slanted ends); when the row runs out, it moves to the next row.
// `blocked` (optional): true if a building may not stand there (e.g. it touches a road inside the lot).
inline Massing packSite(const Polygon& lot, const std::vector<SiteItem>& items, std::vector<Polygon>& paved,
                        double edge = SITE_EDGE, const std::function<bool(const Polygon&)>& blocked = {}) {
    Frame f = lotFrame(lot);
    bool rowsAlongU = (f.maxU - f.minU) > (f.maxV - f.minV);   // rows follow the long direction
    // "a" = along a row, "b" = across rows (front to back), mapped onto the lot frame's u/v
    double aLo = (rowsAlongU ? f.minU : f.minV) + edge, aHi = (rowsAlongU ? f.maxU : f.maxV) - edge;
    double bLo = (rowsAlongU ? f.minV : f.minU) + edge, bHi = (rowsAlongU ? f.maxV : f.maxU) - edge;
    auto rect = [&](double a0, double a1, double b0, double b1) {
        return rowsAlongU ? rectInFrame(f, a0, a1, b0, b1) : rectInFrame(f, b0, b1, a0, a1);
    };
    double bandStart = bLo, bandDepth = 0, cursor = aLo;
    Massing m;

    for (const SiteItem& item : items) {
        double length = std::min(item.length, aHi - aLo);
        if (length < item.length) std::cerr << "  warning: " << item.name << " shortened to fit\n";
        bool placed = false;
        for (int tries = 0; tries < 5000 && !placed && bandStart + item.depth <= bHi; tries++) {
            if (cursor + length > aHi) {   // row is full: drive + parking, then a new row
                if (bandDepth > 0) {
                    paved.push_back(clipToLot(rect(aLo, aHi, bandStart + bandDepth, bandStart + bandDepth + SITE_AISLE), lot));
                    bandStart += bandDepth + SITE_AISLE;
                } else {
                    bandStart += 10;   // empty row that fits nothing: slide back and retry
                }
                cursor = aLo;
                bandDepth = 0;
                continue;
            }
            Polygon box = rect(cursor, cursor + length, bandStart, bandStart + item.depth);
            bool inside = true;
            for (Point2 c : box) inside = inside && insidePolygon(c, lot);
            if (!inside || (blocked && blocked(box))) { cursor += 5; continue; }   // slide along the row (slanted ends, roads); a full row starts a new one

            int n = (int)item.sliceFloors.size();   // cut along the length, one slice per unit
            for (int i = 0; i < n; i++) {
                double s0 = cursor + length * i / n, s1 = cursor + length * (i + 1) / n;
                int fl = item.sliceFloors[i];
                m.volumes.push_back({rect(s0, s1, bandStart, bandStart + item.depth), 12.0 * fl, fl});
            }
            cursor += length + SITE_GAP;
            bandDepth = std::max(bandDepth, item.depth);
            placed = true;
        }
        if (!placed) std::cerr << "  warning: no room left for " << item.name << "\n";
    }
    return m;
}

// One-side layout: apartment bars lined up end to end along one long side of the lot (largest
// first, SITE_GAP apart), sliding inward where a slanted end cuts the lot; bars that run out of
// length go across the front instead. A 60 ft drive + parking runs along the inner side of the
// bars. The opposite long side stays open: townhome rows are packed into the remaining middle.
// `middle` returns the townhome area, `firstTownhome` the index where townhome volumes start.
inline Massing packSiteOneSide(const Polygon& lot, const std::vector<SiteItem>& bars, const std::vector<SiteItem>& townhomes,
                               std::vector<Polygon>& paved, Polygon& middle, size_t& firstTownhome,
                               const std::function<bool(const Polygon&)>& blocked = {}, const Frame* sideFrame = nullptr) {
    Frame f = sideFrame ? *sideFrame : lotFrame(lot);   // the bars' side is f's v = minV edge
    double uLo = f.minU + SITE_EDGE, uHi = f.maxU - SITE_EDGE, vLo = f.minV + SITE_EDGE, vHi = f.maxV - SITE_EDGE;
    auto inside = [&](const Polygon& box) {   // on the lot, and not on a blocked spot (a road)
        for (Point2 c : box) if (!insidePolygon(c, lot)) return false;
        return !(blocked && blocked(box));
    };
    Massing m;
    double sideDepth = 0, frontDepth = 0, frontCursor = vLo;
    std::vector<std::pair<double, double>> taken;   // stretches of the side already used (u from, u to)
    std::vector<SiteItem> leftover;                 // bars that fit neither the side nor the front
    for (const SiteItem& bar : bars) {
        bool ok = false;
        Polygon box;
        // 1) along the side: try every position down the lot's length, 5 ft at a time, from the start,
        //    keeping SITE_GAP from bars already placed. (Starting from the start each time lets a
        //    smaller bar use a stretch a bigger one couldn't, e.g. between the lot's end and a road.)
        for (double u = uLo; !ok && u + bar.length <= uHi; u += 5) {
            bool clear = true;
            for (auto [a, b] : taken) if (u < b + SITE_GAP && u + bar.length + SITE_GAP > a) clear = false;
            if (!clear) continue;
            box = rectInFrame(f, u, u + bar.length, vLo, vLo + bar.depth);
            if (inside(box)) { ok = true; taken.push_back({u, u + bar.length}); sideDepth = std::max(sideDepth, bar.depth); }
        }
        // 2) out of length: turn the corner at u = minU and run along that end (the second street),
        //    beside the side bars; slide in from the end 5 ft at a time where the corner is slanted
        if (!ok) {
            double v0 = std::max(frontCursor, vLo + sideDepth + SITE_GAP);
            for (double u0 = uLo; !ok && u0 <= uLo + 60 && v0 + bar.length <= vHi; u0 += 5) {
                box = rectInFrame(f, u0, u0 + bar.depth, v0, v0 + bar.length);
                if (inside(box)) {
                    ok = true; frontCursor = v0 + bar.length + SITE_GAP; frontDepth = std::max(frontDepth, u0 - uLo + bar.depth);
                }
            }
        }
        if (!ok) { leftover.push_back(bar); continue; }   // 3) tried in the middle, below
        m.volumes.push_back({box, 12.0 * bar.sliceFloors[0], bar.sliceFloors[0]});
    }
    if (sideDepth > 0) {   // drive along the inner side of the side bars
        vLo += sideDepth;
        paved.push_back(clipToLot(rectInFrame(f, uLo + frontDepth, uHi, vLo, vLo + SITE_AISLE), lot));
        vLo += SITE_AISLE;
    }
    if (frontDepth > 0) {  // drive behind the front bars
        uLo += frontDepth;
        paved.push_back(clipToLot(rectInFrame(f, uLo, uLo + SITE_AISLE, vLo, vHi), lot));
        uLo += SITE_AISLE;
    }

    // the middle: the lot cut down to the remaining u/v ranges (stays inside slanted lot lines)
    middle = lot;
    middle = clipHalf(middle, f.origin, f.u, uLo, true);
    middle = clipHalf(middle, f.origin, f.u, uHi, false);
    middle = clipHalf(middle, f.origin, f.v, vLo, true);
    middle = clipHalf(middle, f.origin, f.v, vHi, false);
    // 3) bars that fit neither the side nor the front go in the middle first (e.g. when a road crossing
    //    the lot shortens the side); the townhome rows then keep SITE_GAP away from them.
    std::vector<Polygon> placedInMiddle;
    if (!leftover.empty() && middle.size() >= 3) {
        Massing extra = packSite(middle, leftover, paved, 0, blocked);
        for (auto& v : extra.volumes) { m.volumes.push_back(v); placedInMiddle.push_back(insetPolygon(v.base, -SITE_GAP)); }
    }
    if (m.volumes.size() < bars.size()) std::cerr << "  warning: no room for " << bars.size() - m.volumes.size() << " apartment bar(s)\n";
    auto blockedOrTaken = [&](const Polygon& box) {   // a road, or too close to a bar placed in the middle
        if (blocked && blocked(box)) return true;
        for (Point2 c : box) for (auto& p : placedInMiddle) if (insidePolygon(c, p)) return true;
        for (auto& p : placedInMiddle) for (Point2 c : p) if (insidePolygon(c, box)) return true;
        return false;
    };
    firstTownhome = m.volumes.size();
    if (middle.size() >= 3) {
        Massing inner = packSite(middle, townhomes, paved, 0, blockedOrTaken);   // drives already separate it from the bars
        m.volumes.insert(m.volumes.end(), inner.volumes.begin(), inner.volumes.end());
    }
    return m;
}

// ---- Perimeter layout: apartments along the street edges, bending at corners ----

// A path (polyline) inside the lot, with its cumulative length at each corner.
struct Path { Polygon pts; std::vector<double> at; double length = 0; };
inline Path makePath(const Polygon& pts) {
    Path p{pts, {0}, 0};
    for (size_t i = 1; i < pts.size(); i++) { p.length += std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y); p.at.push_back(p.length); }
    return p;
}
inline Point2 pointAt(const Path& p, double s) {
    for (size_t i = 1; i < p.pts.size(); i++)
        if (s <= p.at[i] || i + 1 == p.pts.size()) {
            double seg = p.at[i] - p.at[i - 1], t = seg > 0 ? (s - p.at[i - 1]) / seg : 0;
            return {p.pts[i - 1].x + (p.pts[i].x - p.pts[i - 1].x) * t, p.pts[i - 1].y + (p.pts[i].y - p.pts[i - 1].y) * t};
        }
    return p.pts.back();
}

// The footprint of the stretch s0..s1 of a path, `half` feet to each side of it: a rectangle on a
// straight stretch, an L (mitered at the bend) where the stretch runs through a corner.
inline Polygon stripPiece(const Path& p, double s0, double s1, double half) {
    Polygon mid = {pointAt(p, s0)};
    for (size_t i = 1; i + 1 < p.pts.size(); i++) if (p.at[i] > s0 && p.at[i] < s1) mid.push_back(p.pts[i]);
    mid.push_back(pointAt(p, s1));
    auto normal = [&](size_t i) {   // left normal of piece i (mid[i] -> mid[i+1])
        double dx = mid[i + 1].x - mid[i].x, dy = mid[i + 1].y - mid[i].y, l = std::hypot(dx, dy);
        return Point2{-dy / l, dx / l};
    };
    Polygon left, right;
    for (size_t i = 0; i < mid.size(); i++) {
        Point2 n;
        double k = half;
        if (i == 0) n = normal(0);
        else if (i + 1 == mid.size()) n = normal(i - 1);
        else {   // miter: along the bisector of the two normals, longer so both sides stay `half` away
            Point2 a = normal(i - 1), b = normal(i);
            n = {a.x + b.x, a.y + b.y};
            double l = std::hypot(n.x, n.y);
            n = {n.x / l, n.y / l};
            k = half / std::max(0.3, n.x * a.x + n.y * a.y);
        }
        left.push_back({mid[i].x + n.x * k, mid[i].y + n.y * k});
        right.push_back({mid[i].x - n.x * k, mid[i].y - n.y * k});
    }
    Polygon out = left;
    out.insert(out.end(), right.rbegin(), right.rend());
    return out;
}

// Apartments on the outside of the site: each bar takes the next stretch of `path` (a line inside
// the lot along the street edges, SITE_EDGE + half a bar deep from them), SITE_GAP apart, largest
// first; a bar running through a corner bends with the lot. A spot whose corners leave the lot or
// that is `blocked` (a road) makes the bar slide 5 ft along. Behind the bars, a SITE_AISLE drive +
// parking strip follows the same path. Townhome rows then fill the rest of the lot, kept SITE_GAP
// from the bars and off the drive and roads. `firstTownhome`: index where townhome volumes start.
inline Massing packSitePerimeter(const Polygon& lot, const Path& path, const std::vector<SiteItem>& bars,
                                 const std::vector<SiteItem>& townhomes, std::vector<Polygon>& paved,
                                 size_t& firstTownhome, const std::function<bool(const Polygon&)>& blocked) {
    Massing m;
    std::vector<Polygon> keepOut;   // bars grown by SITE_GAP, and the drive: no townhome there
    auto onLot = [&](const Polygon& poly) {
        for (Point2 c : poly) if (!insidePolygon(c, lot)) return false;
        return true;
    };
    double cursor = 0;
    for (const SiteItem& bar : bars) {
        bool ok = false;
        for (double s = cursor; !ok && s + bar.length <= path.length; s += 5) {
            Polygon box = stripPiece(path, s, s + bar.length, bar.depth / 2);
            // A bar shallower than the deepest one (a 38 ft low-rise row beside a 64 ft bar) is centered on the
            // same path, so its front would sit farther back. Slide a straight piece out toward the street
            // until the fronts line up.
            double slide = (bars[0].depth - bar.depth) / 2;
            if (slide > 0 && box.size() == 4) {
                double dx = box[1].x - box[0].x, dy = box[1].y - box[0].y, l = std::hypot(dx, dy);
                Point2 n = {-dy / l, dx / l}, c = centerOf(lot), b0 = centerOf(box);
                if ((c.x - b0.x) * n.x + (c.y - b0.y) * n.y > 0) n = {-n.x, -n.y};   // away from the lot's middle
                Polygon moved;
                for (Point2 q : box) moved.push_back({q.x + n.x * slide, q.y + n.y * slide});
                if (onLot(moved) && !(blocked && blocked(moved))) box = moved;
            }
            if (!onLot(box) || (blocked && blocked(box))) continue;
            m.volumes.push_back({box, 12.0 * bar.sliceFloors[0], bar.sliceFloors[0]});
            keepOut.push_back(stripPiece(path, std::max(0.0, s - SITE_GAP), std::min(path.length, s + bar.length + SITE_GAP), bar.depth / 2 + SITE_GAP));
            cursor = s + bar.length + SITE_GAP;
            ok = true;
        }
        if (!ok) std::cerr << "  warning: no room on the street edges for " << bar.name << "\n";
    }
    // drive + parking behind the bars: the path moved inward by half a bar + half the aisle
    if (!m.volumes.empty()) {
        double depth = bars.empty() ? 0 : bars[0].depth;
        Polygon inner;   // the path shifted to the drive's center line (toward the lot's middle)
        Point2 c = centerOf(lot);
        for (size_t i = 0; i < path.pts.size(); i++) {
            size_t a = i == 0 ? 0 : i - 1, b = i == 0 ? 1 : i;
            double dx = path.pts[b].x - path.pts[a].x, dy = path.pts[b].y - path.pts[a].y, l = std::hypot(dx, dy);
            Point2 n = {-dy / l, dx / l};
            if ((c.x - path.pts[i].x) * n.x + (c.y - path.pts[i].y) * n.y < 0) n = {-n.x, -n.y};
            inner.push_back({path.pts[i].x + n.x * (depth / 2 + SITE_AISLE / 2), path.pts[i].y + n.y * (depth / 2 + SITE_AISLE / 2)});
        }
        Path drive = makePath(inner);
        Polygon strip = clipToLot(stripPiece(drive, 0, std::min(drive.length, cursor), SITE_AISLE / 2), lot);
        if (strip.size() >= 3) { paved.push_back(strip); keepOut.push_back(strip); }
    }
    auto blockedOrTaken = [&](const Polygon& box) {
        if (blocked && blocked(box)) return true;
        for (auto& k : keepOut) {
            for (Point2 c : box) if (insidePolygon(c, k)) return true;
            for (Point2 c : k) if (insidePolygon(c, box)) return true;
        }
        return false;
    };
    firstTownhome = m.volumes.size();
    Massing inner = packSite(lot, townhomes, paved, SITE_EDGE, blockedOrTaken);
    m.volumes.insert(m.volumes.end(), inner.volumes.begin(), inner.volumes.end());
    return m;
}

// Group polygons that touch (any corner within `tol` feet of the other's edge): attached townhouse
// units share walls, so each group is one building. Returns the indices in each group.
inline std::vector<std::vector<int>> touchingGroups(const std::vector<Polygon>& polys, double tol) {
    int n = (int)polys.size();
    std::vector<int> parent(n);
    for (int i = 0; i < n; i++) parent[i] = i;
    std::function<int(int)> root = [&](int i) { return parent[i] == i ? i : parent[i] = root(parent[i]); };
    auto touches = [&](const Polygon& a, const Polygon& b) {
        for (Point2 p : a)
            for (size_t k = 0; k < b.size(); k++)
                if (pointSegmentDistance(p, b[k], b[(k + 1) % b.size()]) < tol) return true;
        return false;
    };
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (touches(polys[i], polys[j]) || touches(polys[j], polys[i])) parent[root(i)] = root(j);
    std::map<int, std::vector<int>> groups;
    for (int i = 0; i < n; i++) groups[root(i)].push_back(i);
    std::vector<std::vector<int>> out;
    for (auto& [r, g] : groups) out.push_back(g);
    return out;
}
