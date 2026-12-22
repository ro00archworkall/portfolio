#include <filesystem>
#include <iostream>
#include <map>
#include "csv.h"
#include "massing.h"
#include "parcel.h"
#include "render.h"
#include "site.h"
#include "context.h"

bool CONTEXT_TEST = false;   // --context: add neighbor buildings + ground surfaces, into final/context_test/
char TREE_STYLE = 0;         // --trees=A|B|C: street trees in that style (prototype)

// Cut a CSV cell to fit on one label line: stop at a '|' (some cells hold extra notes), cap the length.
std::string shorten(const std::string& s, size_t maxLen) {
    std::string out = s.substr(0, s.find('|'));
    return out.size() > maxLen ? out.substr(0, maxLen - 3) + "..." : out;
}

// Gross square feet per apartment unit: from the bedroom mix in the description when it has
// one, otherwise 900 (median of Detroit's existing apartment buildings).
double apartmentSqftPerUnit(const Row& r) {
    double mix = sqftPerUnitFromMix(r.at("DofW"));
    return mix > 0 ? mix : estSqftPerUnit(BuildingType::MultiFamily);
}

// An assembled site: the parcels with the same owner as this lot that touch it, directly or
// through each other (from parcels within 400 ft). Outlines in feet from `origin`, this lot
// included. Empty if the owner holds no touching neighbors.
std::vector<Polygon> assembledSite(const std::string& id, const Polygon& lonlat, Point2 origin) {
    auto near = readParcels(fetchNeighborParcels(id, centerOf(lonlat)));
    std::string owner;
    for (auto& p : near) if (p.id == id) owner = p.owner;
    if (owner.empty()) return {};
    std::vector<Polygon> polys;
    int self = -1;
    for (auto& p : near)
        if (p.owner == owner) {
            if (p.id == id) self = (int)polys.size();
            polys.push_back(clean(toFeet(p.outline, origin)));
        }
    for (auto& group : touchingGroups(polys, 2.0))
        if (std::find(group.begin(), group.end(), self) != group.end() && group.size() > 1) {
            std::vector<Polygon> site;
            for (int k : group) site.push_back(polys[k]);
            return site;
        }
    return {};
}

// An apartment bar on an assembled site: 64 ft deep, or a 38 ft deep row if 2 floors or fewer. It is
// lined up with the permit's own parcel (`lot`), which follows the street grid, then tried across the
// site in 5 ft steps. A spot counts only if the bar grown by the 5 ft setback stays on the owner's
// parcels: points every 10 ft along that grown outline, plus the center, must each be inside some
// parcel (lines between the owner's own parcels don't count as edges). It must also stay SHARED_GAP
// clear of every shape in `avoid` (other permits' buildings on the same site).
// Which spot wins:
//   bar: the one whose center is nearest the center of the permit's own lot, either orientation;
//   row: long side along the street only, as near the street end as it can get (10 ft back), then
//        nearest its own lot across the site; if no such spot exists, the bar rule.
// So the building sits on its own parcel and spills onto the owner's other parcels only as needed.
// Empty if no spot works.
const double SHARED_GAP = 15.0;   // feet between two permits' buildings on one assembled site (side yards)
Polygon barOnParcels(const std::vector<Polygon>& parcels, const Polygon& lot, double perFloor, int floors,
                     const std::vector<Polygon>& avoid = {}) {
    Frame f = lotFrame(lot);
    double uLo = 1e18, uHi = -1e18, vLo = 1e18, vHi = -1e18;   // the whole site's extent in this frame
    for (auto& q : parcels)
        for (Point2 p : q) {
            double u = (p.x - f.origin.x) * f.u.x + (p.y - f.origin.y) * f.u.y;
            double v = (p.x - f.origin.x) * f.v.x + (p.y - f.origin.y) * f.v.y;
            uLo = std::min(uLo, u); uHi = std::max(uHi, u); vLo = std::min(vLo, v); vHi = std::max(vHi, v);
        }
    double m = MF_MIN_SETBACK;
    auto onSite = [&](Point2 p) {
        for (auto& q : parcels) if (insidePolygon(p, q)) return true;
        return false;
    };
    auto clearOfOthers = [&](const Polygon& wide) {   // `wide` = the spot grown by SHARED_GAP
        for (auto& o : avoid) {
            if (insidePolygon(centerOf(o), wide) || insidePolygon(centerOf(wide), o)) return false;
            for (Point2 c : o) if (insidePolygon(c, wide)) return false;
            for (int k = 0; k < 4; k++) {
                Point2 a = wide[k], b = wide[(k + 1) % 4];
                double len = std::hypot(b.x - a.x, b.y - a.y);
                for (double t = 0; t <= len; t += 5)
                    if (insidePolygon({a.x + (b.x - a.x) * t / len, a.y + (b.y - a.y) * t / len}, o)) return false;
            }
        }
        return true;
    };
    double ownU = (f.minU + f.maxU) / 2, ownV = (f.minV + f.maxV) / 2;   // the permit lot's center
    for (bool row : {isLowRise(floors), false}) {
        double width = std::min(row ? MF_ROW_DEPTH : MF_BAR_DEPTH, std::sqrt(perFloor)), length = perFloor / width;
        Polygon best;
        double bestDist = 1e18;
        for (double u0 = uLo + m; u0 < uHi; u0 += 5)
            for (double v0 = vLo + m; v0 < vHi; v0 += 5)
                for (bool alongV : {true, false}) {   // bar's length across the lot (along the street), then along it
                    if (row && !alongV) continue;
                    double du = alongV ? width : length, dv = alongV ? length : width;
                    Polygon grown = rectInFrame(f, u0 - m, u0 + du + m, v0 - m, v0 + dv + m);
                    bool ok = onSite(centerOf(grown));
                    for (int k = 0; k < 4 && ok; k++) {   // walk each edge of the grown bar in 10 ft steps
                        Point2 a = grown[k], b = grown[(k + 1) % 4];
                        double len = std::hypot(b.x - a.x, b.y - a.y);
                        for (double t = 0; t <= len && ok; t += 10)
                            ok = onSite({a.x + (b.x - a.x) * t / len, a.y + (b.y - a.y) * t / len});
                    }
                    ok = ok && clearOfOthers(rectInFrame(f, u0 - SHARED_GAP, u0 + du + SHARED_GAP, v0 - SHARED_GAP, v0 + dv + SHARED_GAP));
                    double dist = row ? 3 * std::fabs(u0 - (f.minU + MF_ROW_FRONT)) + std::fabs(v0 + dv / 2 - ownV)
                                      : std::hypot(u0 + du / 2 - ownU, v0 + dv / 2 - ownV);
                    if (ok && dist < bestDist) { bestDist = dist; best = rectInFrame(f, u0, u0 + du, v0, v0 + dv); }
                }
        if (!best.empty()) return best;
        if (!row) break;
    }
    return {};
}

// Low-rise rows that share one assembled site, placed together: side by side along the street end of
// the site, SHARED_GAP apart, in the order their own lots sit along the street. Placing them one at
// a time put the first in the middle of the frontage and pushed the next one behind it (299 behind
// 325 Smith St, 2026-12-17); real rows stand in a line on the street.
// If the frontage is too short for all of them at 38 ft deep, every row gets deeper (and so shorter,
// same floor area) in 6 ft steps up to the 64 ft bar depth, until the line fits.
// `lots` and `perFloor` are in the caller's fixed order; the frame comes from lots[0], so every
// drawing of the site computes the same line. Returns one footprint per lot, or nothing if no line fits.
std::vector<Polygon> rowsTogether(const std::vector<Polygon>& parcels, const std::vector<Polygon>& lots,
                                  const std::vector<double>& perFloor) {
    Frame f = lotFrame(lots[0]);
    auto toU = [&](Point2 p) { return (p.x - f.origin.x) * f.u.x + (p.y - f.origin.y) * f.u.y; };
    auto toV = [&](Point2 p) { return (p.x - f.origin.x) * f.v.x + (p.y - f.origin.y) * f.v.y; };
    double uLo = 1e18, vLo = 1e18, vHi = -1e18, m = MF_MIN_SETBACK;
    for (auto& q : parcels) for (Point2 p : q) { uLo = std::min(uLo, toU(p)); vLo = std::min(vLo, toV(p)); vHi = std::max(vHi, toV(p)); }
    auto onSite = [&](Point2 p) {
        for (auto& q : parcels) if (insidePolygon(p, q)) return true;
        return false;
    };
    auto fits = [&](const Polygon& grown) {   // center + points every 10 ft along the outline, all on the owner's land
        if (!onSite(centerOf(grown))) return false;
        for (int k = 0; k < 4; k++) {
            Point2 a = grown[k], b = grown[(k + 1) % 4];
            double len = std::hypot(b.x - a.x, b.y - a.y);
            for (double s = 0; s <= len; s += 10)
                if (!onSite({a.x + (b.x - a.x) * s / len, a.y + (b.y - a.y) * s / len})) return false;
        }
        return true;
    };
    std::vector<size_t> along(lots.size());   // the rows in street order: by their own lot's place across the site
    std::vector<double> ownV;
    for (size_t i = 0; i < lots.size(); i++) { along[i] = i; ownV.push_back(toV(centerOf(lots[i]))); }
    std::stable_sort(along.begin(), along.end(), [&](size_t a, size_t b) { return ownV[a] < ownV[b]; });

    for (double depth = MF_ROW_DEPTH; depth <= MF_BAR_DEPTH + 0.5; depth += 6) {
        double total = SHARED_GAP * (lots.size() - 1);
        for (double a : perFloor) total += a / depth;
        std::vector<Polygon> best;
        double bestScore = 1e18;
        for (double u0 = uLo + m; u0 <= uLo + 40; u0 += 5)
            for (double start = vLo + m; start + total <= vHi - m; start += 5) {
                std::vector<Polygon> line(lots.size());
                double v = start, score = 3 * std::fabs(u0 - (uLo + MF_ROW_FRONT));
                bool ok = true;
                for (size_t k : along) {
                    double len = perFloor[k] / depth;
                    ok = ok && fits(rectInFrame(f, u0 - m, u0 + depth + m, v - m, v + len + m));
                    line[k] = rectInFrame(f, u0, u0 + depth, v, v + len);
                    score += std::fabs(v + len / 2 - ownV[k]);   // each row near its own lot
                    v += len + SHARED_GAP;
                }
                if (ok && score < bestScore) { bestScore = score; best = line; }
            }
        if (!best.empty()) return best;
    }
    return {};
}

// Lot-inset branch (new construction, or no footprint found): prune thin ends, inset evenly,
// split by type. Adds the area and strip labels.
Massing insetBranch(const Polygon& lot, BuildingType type, int floors, int units, std::vector<std::string>& labels) {
    Footprint fp = planFootprint(lot);
    Massing m = buildMassing(fp.shape, type, floors, units);
    double perFloor = perFloorArea(m);
    double prunedArea = area(lot) - area(fp.buildable);          // thin ends cut off the lot
    double stripArea = area(fp.buildable) - area(fp.shape);      // the open band around the building
    char depthText[16];
    std::snprintf(depthText, sizeof depthText, "%.1f", fp.depth);   // one decimal place
    std::cout << "  lot inset: pruned " << (int)prunedArea << " sq ft; strip " << depthText << " ft deep; per floor "
              << (int)perFloor << " sq ft x " << floors << " floors = " << (int)(perFloor * floors) << " sq ft\n";

    labels.push_back("Source: lot inset (no existing footprint used)");
    labels.push_back("Per floor: " + std::to_string((int)perFloor) + " sq ft   Total: " +
        std::to_string((int)(perFloor * floors)) + " sq ft   Lot: " + std::to_string((int)area(lot)) + " sq ft");
    labels.push_back("Offset strip: " + std::string(depthText) + " ft deep, " + std::to_string((int)stripArea) +
        " sq ft (" + std::to_string((int)std::lround(100 * stripArea / area(fp.buildable))) +
        "% of buildable)   Pruned thin ends: " + std::to_string((int)prunedArea) + " sq ft");
    return m;
}

// Turn an address into a safe file name: letters and digits kept, everything else becomes '_'.
// (Also keeps the shell command in writePng() safe from quotes in addresses.)
std::string fileSafe(const std::string& s) {
    std::string out;
    for (char c : s) out += std::isalnum((unsigned char)c) ? c : '_';
    return out;
}

// The permits page's unit-type bucket for a CSV row (same rule as getTypeBucket() in
// src/pages/permits.astro), so the drawings filter by the page's own categories.
std::string pageTypeBucket(const Row& r) {
    std::string use = r.at("New_use");
    for (char& c : use) c = (char)std::tolower((unsigned char)c);
    int u = toInt(r.at("Units"), 0);
    if (use.find("townhouse") != std::string::npos) return "Townhouse";
    if (u == 1) return "1F";
    if (u == 2) return "2F";
    if (u >= 3 && u <= 4) return "3-4";
    if (u >= 5 && u <= 9) return "5-9";
    if (u >= 10 && u <= 19) return "10-19";
    if (u >= 20) return "20+";
    return "Other";
}

// The web page's data for one drawing, as JSON: parcel, neighborhood, every permit it draws
// (CSV row, CSV units, page bucket), units as drawn, source rule, and new vs. renovation.
// `permits` pairs each CSV row number with its row.
std::string drawingMeta(const std::vector<std::pair<int, const Row*>>& permits, const std::string& parcel,
                        int unitsDrawn, const std::string& source, bool renovation) {
    nlohmann::json meta;
    meta["parcel"] = parcel;
    std::string hood = permits[0].second->at("neighborhood");
    while (!hood.empty() && hood.back() == ' ') hood.pop_back();
    meta["neighborhood"] = hood.empty() ? "Unknown" : hood;
    meta["units_drawn"] = unitsDrawn;
    meta["source"] = source;
    meta["kind"] = renovation ? "renovation" : "new";
    meta["permits"] = nlohmann::json::array();
    for (auto& [i, row] : permits)
        meta["permits"].push_back({{"units", toInt(row->at("Units"), 0)}, {"bucket", pageTypeBucket(*row)},
                                   {"address", shorten(row->at("Ad"), 60)}});
    return meta.dump();
}

// Plain-language type plus unit count for the polished title block, e.g. "Apartment building · 313 units".
std::string typeLabel(BuildingType t, int units) {
    std::string kind = t == BuildingType::MultiFamily ? "Apartment building"
                     : t == BuildingType::Townhome    ? "Townhomes"
                     : units == 2                     ? "Two-family house"
                     : t == BuildingType::SingleFamily ? "Single-family house" : "Building";
    return kind + "  \u00b7  " + std::to_string(units) + (units == 1 ? " unit" : " units");
}

// Which logic-tree branch drew this permit; also the name of its folder in out/.
// `sizeSource` is "stated" or "estimated" for new houses, "" for every other branch.
std::string branchName(const Row& r, BuildingType type, bool usedFootprint, const std::string& sizeSource) {
    if (usedFootprint) return "existing_footprint";
    if (isExistingWork(r)) return "existing_no_footprint";   // footprint missing; fell back to lot inset
    std::string t = typeName(type);
    for (char& c : t) c = (char)std::tolower((unsigned char)c);
    return "new_" + t + (sizeSource.empty() ? "" : "_" + sizeSource);
}

// Site context around a drawing, from city data (see context.h): ground surfaces (roads lowered
// with curbs, walks with joints), neighbor buildings in gray at their recorded heights, street
// trees, dashed centerlines and street names, and a faint line where the window cuts it off.
// The window is lined up with `lot` (feet) and reaches CONTEXT_MARGIN ft beyond the lot and any parcels
// in `onSite` (an assembled site's parcels in use).
// Downloads reach 150 ft past all of that (`lonlat` is the lot's outline). Neighbors whose center lies inside any
// of `onSite` (the lot, site parcels or units already drawn), or that overlap a drawn building
// (an older building on the site), are skipped. Neighbors and trees are
// added to `m`; the ground marks are returned, in drawing order.
std::vector<Ground> addSiteContext(const std::string& id, const Polygon& lonlat, const Polygon& lot, Point2 origin,
                                   Massing& m, const std::vector<Polygon>& onSite) {
    std::vector<Ground> under;
    Frame f = lotFrame(lot);
    double uLo = f.minU, uHi = f.maxU, vLo = f.minV, vHi = f.maxV;   // grown to cover all that is drawn
    auto cover = [&](const Polygon& poly) {
        for (Point2 p : poly) {
            double u = (p.x - f.origin.x) * f.u.x + (p.y - f.origin.y) * f.u.y;
            double v = (p.x - f.origin.x) * f.v.x + (p.y - f.origin.y) * f.v.y;
            uLo = std::min(uLo, u); uHi = std::max(uHi, u); vLo = std::min(vLo, v); vHi = std::max(vHi, v);
        }
    };
    for (auto& q : onSite) cover(q);
    Polygon window = rectInFrame(f, uLo - CONTEXT_MARGIN, uHi + CONTEXT_MARGIN, vLo - CONTEXT_MARGIN, vHi + CONTEXT_MARGIN);
    // Download 150 ft past everything drawn (the window's corners turned back from feet to lon/lat).
    Polygon drawnLonLat;
    double feetPerDegLon = 364000 * std::cos(origin.y * PI / 180);
    for (Point2 p : rectInFrame(f, uLo, uHi, vLo, vHi)) drawnLonLat.push_back({origin.x + p.x / feetPerDegLon, origin.y + p.y / 364000});
    fetchContext(id, lonlat, drawnLonLat);
    std::vector<Surface> surfacesFt;   // all surfaces in feet, NOT cut to the window (for measuring)
    std::vector<Ground> aboveRoad;     // walks, parking, driveways: drawn after the roads and curbs
    for (auto& sf : readSurfaces(id)) {
        Polygon full = clean(toFeet(sf.outline, origin));
        if (full.size() < 3) continue;
        // a road piece under 2,000 sq ft standing on its own is a data fragment, not a street
        if (isRoadCategory(sf.category) && area(full) < 2000) continue;
        std::vector<Polygon> holesFt, holesCut;   // the shape's holes, whole (for measuring) and cut to the window
        for (auto& h : sf.holes) {
            Polygon hf = clean(toFeet(h, origin));
            if (hf.size() < 3) continue;
            holesFt.push_back(hf);
            Polygon hc = clipToLot(hf, window);
            if (hc.size() >= 3) holesCut.push_back(hc);
        }
        surfacesFt.push_back({sf.category, full, holesFt});
        Polygon poly = clipToLot(full, window);   // the drawn part
        if (poly.size() < 3) continue;
        bool road = isRoadCategory(sf.category) || sf.category == "bridge";
        (road ? under : aboveRoad).push_back({surfaceStyle(sf.category), poly, 0, "", road ? ROAD_DROP : 0, holesCut});
        // A road that really runs into the lot (500+ sq ft of it, not a sliver along a lot line) is
        // drawn again, cut to the lot, on top of the lot, so the lot doesn't hide it.
        if (road) {
            Polygon onLot = clipToLot(full, lot);
            if (onLot.size() >= 3 && area(onLot) >= 500) {
                std::vector<Polygon> holesOnLot;
                for (auto& h : holesFt) { Polygon hc = clipToLot(h, lot); if (hc.size() >= 3) holesOnLot.push_back(hc); }
                double inRoad = area(onLot);
                for (auto& h : holesOnLot) inRoad -= area(h);
                if (inRoad >= 500) under.push_back({surfaceStyle(sf.category), onLot, 0, "", ROAD_DROP, holesOnLot, true});
            }
        }
    }
    for (auto& c : curbs(surfacesFt, window)) under.push_back(c);   // road, then curb, then the rest
    auto streets = readStreets(id);
    for (auto& mask : unnamedRoadMasks(streets, origin, surfacesFt, window, onSite)) under.push_back(mask);   // hide drives/stubs
    under.insert(under.end(), aboveRoad.begin(), aboveRoad.end());
    for (auto& j : sidewalkJoints(surfacesFt, window)) under.push_back(j);
    std::vector<Polygon> allBuildings;   // everything standing, for keeping trees clear of it
    for (auto& v : m.volumes) allBuildings.push_back(v.base);
    for (auto& b : readContextBuildings(id)) {
        Polygon outline = clean(toFeet(b.outline, origin));
        if (outline.size() < 3) continue;
        Point2 c = centerOf(outline);
        bool skip = false;
        for (auto& p : onSite) skip = skip || insidePolygon(c, p);
        for (auto& v : m.volumes) {   // also skip anything that overlaps a building already drawn
            if (v.context || v.tree) continue;
            for (Point2 q : outline) skip = skip || insidePolygon(q, v.base);
            for (Point2 q : v.base) skip = skip || insidePolygon(q, outline);
        }
        if (skip) continue;
        Polygon cut = clipToLot(outline, window);
        if (cut.size() < 3) continue;
        Prism neighbor{cut, b.heightFt, 0};
        neighbor.context = true;
        m.volumes.push_back(neighbor);
        allBuildings.push_back(cut);
    }
    if (TREE_STYLE)
        for (auto& spot : streetTreeSpots(surfacesFt, allBuildings))
            if (insidePolygon(spot.p, window)) m.volumes.push_back(treePrism(spot, TREE_STYLE));
    for (auto& mark : streetMarks(streets, origin, window, surfacesFt, onSite)) under.push_back(mark);   // centerlines + names
    under.push_back({TRIM_STYLE, window, 0, ""});   // faint line where the drawing is cut off
    return under;
}

// A permit's parcel as the city has it now: its own ID, or, if that ID was retired, the current parcel at
// the permit's location (the same lookup renderPermit uses). Empty if neither is found.
std::string currentParcel(const std::string& id) {
    std::string path = fetchParcel(id);
    if (!path.empty() && readLonLat(path).size() >= 3) return id;
    std::string nearby = fetchNearbyParcels(id), foundId;
    if (!nearby.empty()) readMatchingParcel(nearby, id, foundId);
    return foundId;
}

int permitFloorsOf(const Row& r);
int apartmentUnitsOf(const Row& r);
inline const std::vector<Row>* ALL_ROWS = nullptr;   // the whole permit list (set in main)

// One floor of a new apartment permit, sq ft: stated square feet, else per-unit estimate x units.
double apartmentPerFloor(const Row& r) {
    auto sqft = parseSquareFeet(r.at("DofW"));
    return (sqft ? *sqft : apartmentSqftPerUnit(r) * apartmentUnitsOf(r)) / permitFloorsOf(r);
}

// Other permits whose building must share this assembled site: new apartment permits (no stated
// dimensions) whose own lot is one of the site's parcels and is too small for them, so they are sent
// to the same same-owner site. Each is returned with its lot (feet from `origin`).
// Without this, each permit was placed as if alone and two buildings landed on one spot
// (299 + 325 Smith St, found 2026-12-17).
struct SiteMate { const Row* row; Polygon lot; };
std::vector<SiteMate> siteMates(const Row& self, const std::vector<Polygon>& siteParcels, Point2 origin) {
    std::vector<SiteMate> out;
    if (!ALL_ROWS) return out;
    for (const Row& r : *ALL_ROWS) {
        if (&r == &self || r.at("ParcelID") == self.at("ParcelID")) continue;
        if (isExistingWork(r) || classify(r) != BuildingType::MultiFamily || parseDimensions(r.at("DofW"))) continue;
        std::string path = fetchParcel(r.at("ParcelID"));
        Polygon lonlat = path.empty() ? Polygon{} : readLonLat(path);
        if (lonlat.size() < 3) continue;
        Polygon lot = clean(toFeet(lonlat, origin));
        bool onSite = false;
        for (auto& q : siteParcels) onSite = onSite || insidePolygon(centerOf(lot), q);
        if (onSite && apartmentPerFloor(r) > MF_MAX_COVERAGE * area(lot)) out.push_back({&r, lot});
    }
    return out;
}

// Run one permit row through the whole pipeline and write out/row<N>_<type>.png.
void renderPermit(const Row& r, int index, bool sharedSite = false) {
    std::string id = r.at("ParcelID");
    BuildingType type = classify(r);
    int permitFloors = toInt(r.at("Floors"), 0);
    auto written = parseStories(r.at("DofW"));
    bool override = written && *written != permitFloors;
    if (override) permitFloors = *written;   // the written description beats the floor field
    int floors = std::max(permitFloors, 1);
    int units  = std::max(toInt(r.at("Units"), 1), 1);
    auto writtenUnits = type == BuildingType::MultiFamily ? parseUnits(r.at("DofW")) : std::nullopt;
    bool unitOverride = writtenUnits && *writtenUnits != units;
    if (unitOverride) units = *writtenUnits;   // the written description beats the units field
    std::cout << "row " << index << ": " << id << "  " << r.at("Ad").substr(0, 30) << "  " << r.at("Permit")
              << ", " << typeName(type) << ", " << units << " units, " << floors << " floors\n";
    if (sharedSite && type == BuildingType::Townhome && !isExistingWork(r)) {
        std::cout << "  townhome on a shared site: drawn by building in out/townhome_buildings/ (./massing --composite)\n";
        return;
    }
    if (override)
        std::cout << "  description says " << *written << " stories; permit field says "
                  << toInt(r.at("Floors"), 0) << "; using " << *written << "\n";
    if (unitOverride)
        std::cout << "  description says " << units << " units; units field says " << r.at("Units")
                  << "; using " << units << "\n";

    std::string path = fetchParcel(id);
    Polygon lonlat = path.empty() ? Polygon{} : readLonLat(path);
    std::string shownParcel = id;   // the parcel the page knows this drawing by (the current one, if retired)
    if (lonlat.size() < 3) {   // retired ID: find the current parcel near the permit's location
        std::string nearby = fetchNearbyParcels(id), foundId;
        if (!nearby.empty()) lonlat = readMatchingParcel(nearby, id, foundId);
        if (lonlat.size() < 3) { std::cout << "  no parcel outline found; skipped\n"; return; }
        std::cout << "  parcel ID retired; using current parcel " << foundId << " at the permit's location\n";
        shownParcel = foundId;
        fetchParcel(foundId);   // its own outline file too: the city map's index reads the parcel by this ID
    }
    Point2 origin = lonlat[0];   // lot and buildings measured from the same corner
    Polygon lot = clean(toFeet(lonlat, origin));
    // Streets around this lot, so lotFrame() can tell the front (street) end from the back.
    fetchContext(id, lonlat);
    FRONT_STREETS.clear();
    for (auto& st : readStreets(id)) FRONT_STREETS.push_back(toFeet(st.path, origin));

    std::vector<std::string> labels = {
        shorten(r.at("Ad"), 60) + "  (parcel " + id + ")",
        "Permit: " + r.at("Permit") + "   Use: " + shorten(r.at("New_use"), 50),
    };

    // First branch: work on an existing building -> draw the city's footprint for it.
    std::vector<Building> bldgs;
    if (isExistingWork(r)) {
        std::string bpath = fetchBuildings(id, lonlat);
        if (!bpath.empty()) bldgs = readBuildings(bpath, id, lonlat);
        for (auto& b : bldgs) b.outline = clean(toFeet(b.outline, origin));
    }
    int mainIdx = mainBuilding(bldgs);

    Massing m;
    std::vector<Polygon> siteParcels;   // filled only when a building needs its owner's assembled site
    std::string sizeSource;   // "stated" or "estimated" for new houses; sorts them into folders
    if (mainIdx >= 0) {
        if (permitFloors <= 0) floors = std::max((int)std::ceil(bldgs[mainIdx].stories), 1);   // permit blank
        m = existingMassing(bldgs, mainIdx, floors);
        double perFloor = area(bldgs[mainIdx].outline);
        int accessories = (int)m.volumes.size() - 1;
        std::cout << "  existing footprint: " << (int)perFloor << " sq ft x " << floors << " floors; "
                  << accessories << " accessory building(s); city says " << bldgs[mainIdx].stories << " stories\n";
        labels.push_back(typeName(type) + ", " + std::to_string(units) + " units, " + std::to_string(floors) +
                         " floors (permit)   City footprint data: " + std::to_string(bldgs[mainIdx].stories).substr(0, 4) + " stories");
        bool addition = r.at("Permit").find("Addition") != std::string::npos;
        labels.push_back("Source: existing building footprint (city data, 2020)" +
                         std::string(addition ? ", pre-addition outline" : "") + " + " +
                         std::to_string(accessories) + " accessory building(s)");
        labels.push_back("Per floor: " + std::to_string((int)perFloor) + " sq ft   Total: " +
                         std::to_string((int)(perFloor * floors)) + " sq ft   Lot: " + std::to_string((int)area(lot)) + " sq ft");
    } else if (auto dims = parseDimensions(r.at("DofW"))) {
        // Second branch: the permit states the house's size -> draw exactly that rectangle.
        Polygon house = placeHouse(lot, dims->width, dims->length);
        sizeSource = "stated";
        m.volumes.push_back({house, 12.0 * floors, floors});
        double perFloor = area(house);
        char sizeText[48];
        std::snprintf(sizeText, sizeof sizeText, "%.1f ft wide x %.1f ft long", dims->width, dims->length);
        std::cout << "  stated dimensions: " << sizeText << " = " << (int)perFloor << " sq ft x " << floors << " floors\n";
        labels.push_back(typeName(type) + ", " + std::to_string(units) + " units, " + std::to_string(floors) + " floors");
        labels.push_back("Source: permit's stated dimensions, " + std::string(sizeText) +
                         "; front setback 20% of depth, sides 15% of width");
        labels.push_back("Per floor: " + std::to_string((int)perFloor) + " sq ft   Total: " +
                         std::to_string((int)(perFloor * floors)) + " sq ft   Lot: " + std::to_string((int)area(lot)) + " sq ft");
    } else if (!isExistingWork(r) && type == BuildingType::Townhome) {
        // Townhome branch: unit groups from the description, 20 x 43 ft units in one attached row.
        auto groups = parseUnitGroups(r.at("DofW"), toInt(r.at("Units"), 1), floors);
        m = townhomeRow(lot, groups);
        sizeSource = "estimated";
        int n = (int)m.volumes.size();
        std::string groupText;
        for (auto& g : groups)
            groupText += (groupText.empty() ? "" : " + ") + std::to_string(g.count) + " x " + std::to_string(g.floors) + " floors";
        double perUnit = area(m.volumes[0].base);
        std::cout << "  townhomes: " << groupText << "; " << (int)perUnit << " sq ft footprint per unit\n";
        labels.push_back(typeName(type) + ", " + std::to_string(n) + " units (" + groupText + ")");
        labels.push_back("Source: ESTIMATED unit 20 x 43 ft (median stated new-house footprint), attached in one row");
        double total = 0;
        for (auto& v : m.volumes) total += area(v.base) * v.floorLines;
        labels.push_back("Per unit footprint: " + std::to_string((int)perUnit) + " sq ft   Total: " +
                         std::to_string((int)total) + " sq ft   Lot: " + std::to_string((int)area(lot)) + " sq ft");
    } else if (!isExistingWork(r) && type == BuildingType::MultiFamily) {
        // Multi-family branch: stated square feet, else bedroom mix or 900 per unit; shape follows the lot.
        // If one floor won't fit on the lot (over 90%), use the owner's assembled site instead.
        auto sqft = parseSquareFeet(r.at("DofW"));
        double perUnit = apartmentSqftPerUnit(r);
        double total = sqft ? *sqft : perUnit * units;
        sizeSource = sqft ? "stated" : "estimated";
        Polygon site = lot;
        double siteArea = area(lot);
        if (total / floors > MF_MAX_COVERAGE * area(lot)) {
            siteParcels = assembledSite(id, lonlat, origin);
            if (!siteParcels.empty()) {
                std::vector<Point2> pts;
                siteArea = 0;
                for (auto& p : siteParcels) { pts.insert(pts.end(), p.begin(), p.end()); siteArea += area(p); }
                site = convexHull(pts);
                std::cout << "  lot too small: assembled site of " << siteParcels.size() << " same-owner parcels, "
                          << (int)siteArea << " sq ft\n";
            }
        }
        std::string shapeName;
        double rowDepth = MF_ROW_DEPTH;   // a row's actual depth, for its label
        Polygon footprint;
        if (!siteParcels.empty()) {   // assembled site: a bar on the owner's land, if one fits
            // Every permit sent to this site is placed in one fixed order (most units first, then parcel
            // ID), each keeping clear of the ones before it, so each drawing agrees on who stands where.
            struct Placing { std::string parcel; int units; Polygon lot; double perFloor; int floors; bool self; };
            std::vector<Placing> order = {{id, units, lot, total / floors, floors, true}};
            for (auto& mate : siteMates(r, siteParcels, origin))
                order.push_back({mate.row->at("ParcelID"), apartmentUnitsOf(*mate.row), mate.lot, apartmentPerFloor(*mate.row),
                                 permitFloorsOf(*mate.row), false});
            std::stable_sort(order.begin(), order.end(), [](const Placing& a, const Placing& b) {
                return a.units != b.units ? a.units > b.units : a.parcel < b.parcel;
            });
            // All low-rise: one line of rows along the street (rowsTogether). Otherwise, or if no line
            // fits, one at a time in that order.
            bool allLow = order.size() > 1;
            std::vector<Polygon> lotsInOrder;
            std::vector<double> areasInOrder;
            for (auto& p : order) { allLow = allLow && isLowRise(p.floors); lotsInOrder.push_back(p.lot); areasInOrder.push_back(p.perFloor); }
            std::vector<Polygon> line = allLow ? rowsTogether(siteParcels, lotsInOrder, areasInOrder) : std::vector<Polygon>{};
            std::vector<Polygon> taken;
            for (size_t k = 0; k < order.size(); k++) {
                Polygon spot = !line.empty() ? line[k] : barOnParcels(siteParcels, order[k].lot, order[k].perFloor, order[k].floors, taken);
                if (order[k].self) { footprint = spot; break; }
                if (!spot.empty()) taken.push_back(spot);
            }
            if (order.size() > 1)
                std::cout << "  site shared with " << order.size() - 1 << " other permit(s); "
                          << (!line.empty() ? "rows placed in one line along the street" : "placed one at a time, clear of the ones before") << "\n";
            if (!footprint.empty()) {
                double side1 = std::hypot(footprint[1].x - footprint[0].x, footprint[1].y - footprint[0].y);
                double side2 = std::hypot(footprint[2].x - footprint[1].x, footprint[2].y - footprint[1].y);
                rowDepth = std::min(side1, side2);
                shapeName = isLowRise(floors) && rowDepth < MF_BAR_DEPTH - 1 ? "row" : "bar";
                // Draw only the parcels the building stands on, plus the permit's own: points every 5 ft
                // along the bar's outline (and its center) say which parcels it covers.
                std::vector<Point2> probe = {centerOf(footprint)};
                for (size_t k = 0; k < footprint.size(); k++) {
                    Point2 a = footprint[k], b = footprint[(k + 1) % footprint.size()];
                    double len = std::hypot(b.x - a.x, b.y - a.y);
                    for (double t = 0; t < len; t += 5) probe.push_back({a.x + (b.x - a.x) * t / len, a.y + (b.y - a.y) * t / len});
                }
                std::vector<Polygon> used;
                for (auto& q : siteParcels) {
                    bool keep = insidePolygon(centerOf(lot), q) || insidePolygon(centerOf(q), footprint);
                    for (Point2 pt : probe) keep = keep || insidePolygon(pt, q);
                    if (keep) used.push_back(q);
                }
                siteParcels = used;
                siteArea = 0;
                for (auto& q : siteParcels) siteArea += area(q);
            }
        }
        if (footprint.empty()) footprint = apartmentFootprint(site, total / floors, shapeName, floors);
        m.volumes.push_back({footprint, 12.0 * floors, floors});
        double perFloor = area(footprint);
        std::cout << "  " << sizeSource << " multi-family: " << (int)total << " sq ft total (" << (int)perUnit << "/unit) -> "
                  << (int)perFloor << " sq ft per floor x " << floors << " floors (" << (int)(100 * perFloor / siteArea)
                  << "% of site, " << shapeName << ")\n";
        labels.push_back(typeName(type) + ", " + std::to_string(units) + " units, " + std::to_string(floors) + " floors");
        labels.push_back(sqft ? "Source: permit's stated " + std::to_string((int)*sqft) + " sq ft"
                              : "Source: ESTIMATED, " + std::to_string((int)perUnit) + " sq ft per unit (" +
                                (sqftPerUnitFromMix(r.at("DofW")) > 0 ? "bedroom mix" : "Detroit apartment median") + ") x " +
                                std::to_string(units) + " units");
        if (!siteParcels.empty())
            labels.push_back("Site: " + std::to_string(siteParcels.size()) + " touching parcels with the same owner, " +
                             std::to_string((int)siteArea) + " sq ft");
        labels.push_back(shapeName == "row"
            ? "Shape: " + std::to_string((int)std::lround(rowDepth)) + " ft deep walk-up row (2 floors or fewer), long side on the street, 10 ft back"
            : shapeName == "bar"
            ? "Shape: 64 ft deep apartment bar (double-loaded corridor), placed like a house"
            : "Shape: bar didn't fit; lot inset evenly to that area (5 ft setback, 2 ft if dense; max 90%), small jogs smoothed");
        labels.push_back("Per floor: " + std::to_string((int)perFloor) + " sq ft   Total: " + std::to_string((int)(perFloor * floors)) +
                         " sq ft   Site: " + std::to_string((int)siteArea) + " sq ft (" +
                         std::to_string((int)(100 * perFloor / siteArea)) + "% covered)");
    } else if (auto sqft = parseSquareFeet(r.at("DofW"))) {
        // Third branch: the permit states total square feet -> that area per floor, as a rectangle.
        Polygon house = placeHouseByArea(lot, *sqft / floors);
        sizeSource = "stated";
        m.volumes.push_back({house, 12.0 * floors, floors});
        double perFloor = area(house);
        std::cout << "  stated square feet: " << (int)*sqft << " / " << floors << " floors = " << (int)perFloor
                  << " sq ft per floor\n";
        labels.push_back(typeName(type) + ", " + std::to_string(units) + " units, " + std::to_string(floors) + " floors");
        labels.push_back("Source: permit's stated " + std::to_string((int)*sqft) +
                         " sq ft, split evenly per floor; rectangle about 1:2, placed like stated dimensions");
        labels.push_back("Per floor: " + std::to_string((int)perFloor) + " sq ft   Total: " +
                         std::to_string((int)(perFloor * floors)) + " sq ft   Lot: " + std::to_string((int)area(lot)) + " sq ft");
    } else if (!isExistingWork(r) && (type == BuildingType::SingleFamily || type == BuildingType::MultiFamily)) {
        // Fourth branch: new single- or multi-family with no stated size -> estimate per unit.
        Polygon house = placeHouseEstimated(lot, type, units, floors);
        sizeSource = "estimated";
        m.volumes.push_back({house, 12.0 * floors, floors});
        double perFloor = area(house);
        std::cout << "  estimated: " << (int)perFloor << " sq ft per floor x " << floors << " floors\n";
        labels.push_back(typeName(type) + ", " + std::to_string(units) + " units, " + std::to_string(floors) + " floors");
        labels.push_back("Source: ESTIMATED, " + std::to_string((int)estSqftPerUnit(type)) +
                         " sq ft per unit x " + std::to_string(units) + " units, max 40% lot coverage");
        labels.push_back("Per floor: " + std::to_string((int)perFloor) + " sq ft   Total: " +
                         std::to_string((int)(perFloor * floors)) + " sq ft   Lot: " + std::to_string((int)area(lot)) + " sq ft");
    } else {
        if (isExistingWork(r)) std::cout << "  no existing footprint found; using lot inset\n";
        labels.push_back(typeName(type) + ", " + std::to_string(units) + " units, " + std::to_string(floors) + " floors");
        m = insetBranch(lot, type, floors, units, labels);
    }
    // A detached garage stated in a new-house permit becomes a 1-story accessory volume at the rear.
    if (!sizeSource.empty())
        if (auto g = parseDimensions(r.at("DofW"), true)) {
            m.volumes.push_back({placeGarage(lot, g->width, g->length), GARAGE_HEIGHT, 0});
            std::cout << "  detached garage: " << g->width << " x " << g->length << " ft\n";
            labels.push_back("Plus detached garage " + std::to_string((int)g->width) + " x " +
                             std::to_string((int)g->length) + " ft (stated), 10 ft tall, at the rear");
        }

    // Same page orientation for every lot, front toward the viewer. The front is the end nearer
    // the main building: the existing house, or the first (new) volume.
    Point2 mainCenter = mainIdx >= 0 ? centerOf(bldgs[mainIdx].outline)
                      : m.volumes.empty() ? centerOf(lot) : centerOf(m.volumes[0].base);
    // Orientation follows the permit's own lot, even on an assembled site: the building is lined
    // up with that lot, so its edges land on the isometric axes like every other drawing.
    // Renovations (rehab, addition, change of use) are colored apart from new construction.
    if (isExistingWork(r))
        for (auto& v : m.volumes) v.renovation = true;

    // Site context (polished output): real neighbors, ground, curbs, street names, street trees.
    std::vector<Ground> under;
    if (CONTEXT_TEST || FINAL_STYLE) {
        std::vector<Polygon> onSite = siteParcels;
        onSite.push_back(lot);
        under = addSiteContext(id, lonlat, lot, origin, m, onSite);
    }

    Polygon frameLot = lot;
    std::vector<Polygon> extras = siteParcels;   // ground shapes turn with the scene
    for (auto& u : under) extras.push_back(u.pts);   // (curbs and labels turn with their points)
    for (auto& u : under) extras.insert(extras.end(), u.holes.begin(), u.holes.end());   // holes turn too
    orientToViewer(frameLot, m, mainCenter, &extras);
    siteParcels.assign(extras.begin(), extras.begin() + siteParcels.size());
    for (size_t k = 0; k < under.size(); k++) under[k].pts = extras[siteParcels.size() + k];
    for (size_t k = 0, at = siteParcels.size() + under.size(); k < under.size(); k++)
        for (auto& h : under[k].holes) h = extras[at++];
    std::string branch = branchName(r, type, mainIdx >= 0, sizeSource);
    // Named by address first; the row number keeps permits at the same address apart.
    // Named by address and parcel ID, not CSV row: rows shift when new permits arrive, and the
    // hourly run must give an unchanged permit the same file name (no churn in git).
    std::string name = fileSafe(shorten(r.at("Ad"), 40)) + "_" + fileSafe(id);
    std::string meta = drawingMeta({{index, &r}}, shownParcel, units, branch, isExistingWork(r));
    writePng(sceneFaces(siteParcels.empty() ? std::vector<Polygon>{frameLot} : siteParcels, {}, m, under), labels,
             (CONTEXT_TEST ? std::string("context_test/") + (TREE_STYLE ? std::string("trees_") + TREE_STYLE + "/" : "") +
                                 "margin_" + std::to_string((int)CONTEXT_MARGIN) + "/" : branch + "/") + name, {shorten(r.at("Ad"), 40), typeLabel(type, units)}, id, meta);
}

// Floors for a permit: the written story count in the description wins over the Floors field.
int permitFloorsOf(const Row& r) {
    auto written = parseStories(r.at("DofW"));
    return std::max(written ? *written : toInt(r.at("Floors"), 1), 1);
}

// Units for an apartment permit: a written unit count ("42 Unit") wins over the Units field.
int apartmentUnitsOf(const Row& r) {
    auto written = parseUnits(r.at("DofW"));
    return std::max(written ? *written : toInt(r.at("Units"), 1), 1);
}

// Turn a multi-shape scene to the standard page orientation, then write it as a PNG.
// `frameLot` sets the orientation; grounds and paving turn with it.
void writeScene(Polygon frameLot, std::vector<Polygon> grounds, std::vector<Polygon> paved, Massing m,
                const std::vector<std::string>& labels, const std::string& name,
                const std::vector<std::string>& essentials, const std::string& parcelId,
                std::vector<Ground> under = {}, const std::string& metaJson = "") {
    std::vector<Polygon> extras = grounds;   // every ground shape turns with the scene
    extras.insert(extras.end(), paved.begin(), paved.end());
    for (auto& u : under) extras.push_back(u.pts);
    for (auto& u : under) extras.insert(extras.end(), u.holes.begin(), u.holes.end());   // holes turn too
    orientToViewer(frameLot, m, centerOf(m.volumes[0].base), &extras);
    grounds.assign(extras.begin(), extras.begin() + grounds.size());
    paved.assign(extras.begin() + grounds.size(), extras.begin() + grounds.size() + paved.size());
    for (size_t k = 0; k < under.size(); k++) under[k].pts = extras[grounds.size() + paved.size() + k];
    for (size_t k = 0, at = grounds.size() + paved.size() + under.size(); k < under.size(); k++)
        for (auto& h : under[k].holes) h = extras[at++];
    for (auto& l : labels) std::cout << "  " << l << "\n";
    writePng(sceneFaces(grounds, paved, m, under), labels, (CONTEXT_TEST ? "context_test/" : "") + name, essentials, parcelId, metaJson);
}

// Composite drawing of every permit on one parcel (`id`: the parcel as the city has it now, so a permit
// filed under a retired ID is included), into out/composite/.
//  Condo site (ID like 06005913.051 with sibling parcels): draw all sibling parcels as the site,
//    and each permit's unit on its own parcel, found by the address its description starts with.
//  Otherwise: lay the buildings out on the lot with packSite() (apartment bars first, largest
//    first, then townhome rows), with drives and parking between rows.
void renderSite(const std::vector<Row>& rows, const std::vector<int>& idx, const std::string& id) {
    FRONT_STREETS.clear();   // shared sites keep their own placement rules (see site.h)
    const Row& first = rows[idx[0]];   // the largest permit (the caller lists them most units first)
    std::cout << "site " << id << "  " << shorten(first.at("Ad"), 30) << ": " << idx.size() << " permits\n";

    std::vector<Polygon> grounds, paved;
    Polygon frameLot;   // the shape whose frame sets the page orientation
    Massing m;
    std::vector<std::string> lines;   // one label line per building
    double totalArea = 0;
    Polygon boxLonLat, siteFeet;      // for the site context: download box (lon/lat) and site outline (feet)
    Point2 siteOrigin{0, 0};

    std::vector<ParcelRecord> siblings;
    if (id.find('.') != std::string::npos && id.size() > 9) siblings = readParcels(fetchSiblingParcels(id));

    if (siblings.size() > 1) {
        Point2 origin = siblings[0].outline[0];
        siteOrigin = origin;
        for (auto& sib : siblings) boxLonLat.insert(boxLonLat.end(), sib.outline.begin(), sib.outline.end());
        std::vector<Point2> all;
        for (auto& sib : siblings) {
            sib.outline = clean(toFeet(sib.outline, origin));
            grounds.push_back(sib.outline);
            all.insert(all.end(), sib.outline.begin(), sib.outline.end());
        }
        siteFeet = convexHull(all);
        std::map<int, int> permitted;   // sibling index -> permit row
        for (int i : idx) {
            std::string own = parseOwnAddress(rows[i].at("DofW"));
            int floors = permitFloorsOf(rows[i]);
            auto match = std::find_if(siblings.begin(), siblings.end(), [&](const ParcelRecord& p) {
                return !own.empty() && p.address == own;
            });
            if (match == siblings.end()) { std::cout << "  row " << i << ": no parcel for '" << own << "'\n"; continue; }
            m.volumes.push_back({match->outline, 12.0 * floors, floors});
            permitted[(int)(match - siblings.begin())] = i;
            totalArea += area(match->outline) * floors;
            lines.push_back("Row " + std::to_string(i) + ": " + own + " (parcel " + match->id + "), " +
                            std::to_string(floors) + " floors, " + std::to_string((int)area(match->outline)) + " sq ft footprint");
        }
        lines.push_back("Method: each unit drawn on its own condo parcel; all " + std::to_string(siblings.size()) +
                        " parcels of the development shown");
        // orientation follows a permitted unit's own parcel, so the units sit on the isometric axes
        frameLot = m.volumes.empty() ? convexHull(all) : m.volumes[0].base;

        // Building-level drawings: condo parcels that touch form one attached townhouse building.
        // One drawing per building with a permitted unit; its unpermitted neighbors are light gray
        // context at the same height.
        for (auto& group : touchingGroups(grounds, 1.5)) {
            int floors = 0;
            for (int k : group) if (permitted.count(k)) floors = std::max(floors, permitFloorsOf(rows[permitted[k]]));
            if (floors == 0) continue;   // no permitted unit in this building
            Massing b;
            std::vector<Point2> pts;
            std::string names;
            for (int k : group) {
                Prism unit{siblings[k].outline, 12.0 * floors, floors};
                unit.context = !permitted.count(k);
                b.volumes.push_back(unit);
                pts.insert(pts.end(), siblings[k].outline.begin(), siblings[k].outline.end());
                if (permitted.count(k)) names += (names.empty() ? "" : ", ") + siblings[k].address;
            }
            Polygon yard = insetPolygon(convexHull(pts), -15);   // a 15 ft margin around the building
            std::vector<std::string> bl = {
                "Townhouse building at " + shorten(first.at("Ad"), 30) + " (condo parcels " + id.substr(0, 8) + ".*)",
                "Permitted units (purple): " + names,
                std::to_string(group.size()) + " attached units in this building; gray = neighbors not in this CSV, shown at the same " +
                    std::to_string(floors) + " floors",
                "Unit footprints are the condo parcels themselves",
            };
            std::string own = parseOwnAddress(rows[permitted.begin()->second].at("DofW"));
            for (auto& [k, row] : permitted)
                if (std::find(group.begin(), group.end(), k) != group.end()) { own = siblings[k].address; break; }
            std::string title = own.substr(0, 1) + std::string(own.begin() + 1, own.end());
            for (size_t c = 1; c < title.size(); c++)   // "3694 TRUMBULL" -> "3694 Trumbull"
                if (std::isalpha((unsigned char)title[c]) && title[c - 1] != ' ') title[c] = (char)std::tolower((unsigned char)title[c]);
            writeScene(siblings[group[0]].outline, {yard}, {}, b, bl, "townhome_buildings/" + fileSafe(own) + "_building",
                       {title + " townhouse building", typeLabel(BuildingType::Townhome, (int)group.size())}, id);
        }
    } else {
        Polygon lonlat = readLonLat(fetchParcel(id));
        if (lonlat.size() < 3) { std::cout << "  no parcel outline; skipped\n"; return; }
        Polygon lot = clean(toFeet(lonlat, lonlat[0]));
        grounds.push_back(lot);
        frameLot = lot;
        boxLonLat = lonlat;
        siteOrigin = lonlat[0];
        siteFeet = lot;

        std::vector<SiteItem> bars, rowsOfTownhomes;
        for (int i : idx) {
            const Row& r = rows[i];
            BuildingType type = classify(r);
            int floors = permitFloorsOf(r);
            std::string name = parseBuildingName(r.at("DofW"));
            name = name.empty() ? "row " + std::to_string(i) : "Bldg " + name;
            if (type == BuildingType::Townhome) {
                auto groups = parseUnitGroups(r.at("DofW"), toInt(r.at("Units"), 1), floors);
                std::vector<int> slices;
                for (auto& g : groups) for (int k = 0; k < g.count; k++) slices.push_back(g.floors);
                rowsOfTownhomes.push_back({name + ", " + std::to_string(slices.size()) + " townhomes",
                                           slices.size() * TOWNHOME_UNIT_WIDTH, TOWNHOME_UNIT_DEPTH, slices});
            } else {
                int units = type == BuildingType::MultiFamily ? apartmentUnitsOf(r) : std::max(toInt(r.at("Units"), 1), 1);
                double perFloor = (type == BuildingType::MultiFamily ? apartmentSqftPerUnit(r) : estSqftPerUnit(type)) * units / floors;
                double depth = apartmentBarDepth(floors);   // 64 ft bar, or a 38 ft row if 2 floors or fewer
                bars.push_back({name + ", " + std::to_string(units) + " apartments", perFloor / depth, depth, {floors}});
            }
        }
        std::sort(bars.begin(), bars.end(), [](const SiteItem& a, const SiteItem& b) { return a.length > b.length; });
        std::vector<SiteItem> items = bars;   // apartments nearest the street, townhomes behind
        items.insert(items.end(), rowsOfTownhomes.begin(), rowsOfTownhomes.end());
        Polygon middle;
        size_t firstTownhome = 0;
        // Roads that run inside the parcel (2025 paved data): no building may stand on them. A spot
        // is blocked if any point of a 5 ft grid over the building's footprint is on a road.
        fetchContext(id, lonlat);
        std::vector<Surface> roadsFt;
        for (auto& sf : readSurfaces(id)) {
            if (!isRoadCategory(sf.category)) continue;
            Surface s{sf.category, clean(toFeet(sf.outline, siteOrigin)), {}};
            for (auto& h : sf.holes) s.holes.push_back(clean(toFeet(h, siteOrigin)));
            roadsFt.push_back(s);
        }
        auto onARoad = [&](const Polygon& shape) {   // any footprint: test a 5 ft grid of points inside it
            double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
            for (Point2 c : shape) { x0 = std::min(x0, c.x); y0 = std::min(y0, c.y); x1 = std::max(x1, c.x); y1 = std::max(y1, c.y); }
            for (double x = x0; x <= x1; x += 5)
                for (double y = y0; y <= y1; y += 5)
                    if (insidePolygon({x, y}, shape) && onRoad(roadsFt, {x, y})) return true;
            return false;
        };
        // Road hierarchy, by paved width: the apartments line up along the lot edge that faces the
        // widest road (the street data has no road class; the more important road is usually wider).
        // From each edge's middle, step outward until on a road, then measure across it.
        size_t bestEdge = 0;
        double bestWidth = -1, bestLen = 0;
        std::vector<double> edgeWidth(lot.size(), 0);   // paved width of the road each edge faces (0 = none)
        for (size_t e = 0; e < lot.size(); e++) {
            Frame fe = frameAlongEdge(lot, e);
            Point2 a = lot[e], b = lot[(e + 1) % lot.size()], mid = {(a.x + b.x) / 2, (a.y + b.y) / 2};
            double len = std::hypot(b.x - a.x, b.y - a.y), width = 0;
            if (len < 60) continue;   // too short to face a street with buildings
            double d = 0;
            while (d < 80 && !onRoad(roadsFt, {mid.x - fe.v.x * d, mid.y - fe.v.y * d})) d += 1;   // out to the road
            if (d < 80) {
                double d1 = d;
                while (d1 < d + 150 && onRoad(roadsFt, {mid.x - fe.v.x * d1, mid.y - fe.v.y * d1})) d1 += 1;
                width = d1 - d;
            }
            edgeWidth[e] = width;
            if (width > bestWidth + 2 || (std::fabs(width - bestWidth) <= 2 && len > bestLen)) { bestWidth = width; bestLen = len; bestEdge = e; }
        }
        // The street path: along the widest road's edge, then around the corner onto the wider of its
        // two neighboring edges' roads (Conner, then Frankfort), SITE_EDGE + half a bar inside the lot.
        size_t n = lot.size(), before = (bestEdge + n - 1) % n, after = (bestEdge + 1) % n;
        bool cornerAtEnd = edgeWidth[after] >= edgeWidth[before];   // second street meets the edge's end
        size_t second = cornerAtEnd ? after : before;
        double inset = SITE_EDGE + MF_BAR_DEPTH / 2;
        auto shifted = [&](size_t e) {   // edge e moved inward by `inset`: {start, end}
            Frame fe = frameAlongEdge(lot, e);
            Point2 a = lot[e], b = lot[(e + 1) % n];
            return std::make_pair(Point2{a.x + fe.v.x * inset, a.y + fe.v.y * inset}, Point2{b.x + fe.v.x * inset, b.y + fe.v.y * inset});
        };
        auto meet = [](std::pair<Point2, Point2> p, std::pair<Point2, Point2> q) {   // where two lines cross
            Point2 d1 = {p.second.x - p.first.x, p.second.y - p.first.y}, d2 = {q.second.x - q.first.x, q.second.y - q.first.y};
            double den = d1.x * d2.y - d1.y * d2.x;
            if (std::fabs(den) < 1e-9) return p.second;
            double t = ((q.first.x - p.first.x) * d2.y - (q.first.y - p.first.y) * d2.x) / den;
            return Point2{p.first.x + d1.x * t, p.first.y + d1.y * t};
        };
        auto main1 = shifted(bestEdge), side2 = shifted(second);
        Point2 corner = meet(main1, side2);
        Polygon pathPts = cornerAtEnd ? Polygon{main1.first, corner, side2.second}     // Conner, then onto Frankfort
                                      : Polygon{main1.second, corner, side2.first};
        std::cout << "  apartments on the street edges: widest road " << (int)bestWidth << " ft, then around the corner ("
                  << (int)edgeWidth[second] << " ft)\n";
        m = packSitePerimeter(lot, makePath(pathPts), bars, rowsOfTownhomes, paved, firstTownhome, onARoad);
        (void)middle;

        for (auto& item : items)
            lines.push_back(item.name + ": " + std::to_string((int)item.length) + " x " + std::to_string((int)item.depth) +
                            " ft, " + std::to_string(*std::max_element(item.sliceFloors.begin(), item.sliceFloors.end())) + " floors max");
        for (auto& v : m.volumes) totalArea += area(v.base) * v.floorLines;
        lines.push_back("Method: apartment bars (64 ft deep; 38 ft if 2 floors or fewer) end to end along one long side, 40 ft apart, with a");
        lines.push_back("        60 ft drive + parking inside (gray); townhome rows (20 x 43 ft units) fill the rest; other side left open");

        // Building-level townhome drawings, at the scale of the Lincoln ones: units that touch form
        // one attached row; one drawing per row, cropped to a 15 ft yard around it.
        if (firstTownhome < m.volumes.size()) {
            std::vector<Polygon> bases;
            for (size_t k = firstTownhome; k < m.volumes.size(); k++) bases.push_back(m.volumes[k].base);
            auto groups = touchingGroups(bases, 1.5);
            for (size_t g = 0; g < groups.size(); g++) {
                Massing row;
                std::vector<Point2> pts;
                for (int k : groups[g]) {
                    row.volumes.push_back(m.volumes[firstTownhome + k]);
                    pts.insert(pts.end(), bases[k].begin(), bases[k].end());
                }
                // rows were placed in the order of rowsOfTownhomes, so group g is item g
                std::string rowName = g < rowsOfTownhomes.size() ? rowsOfTownhomes[g].name : "row " + std::to_string(g + 1);
                Polygon yard = insetPolygon(convexHull(pts), -15);
                std::vector<std::string> bl = {
                    "Townhouse building at " + shorten(first.at("Ad"), 30) + " (parcel " + id + ")",
                    rowName + ", attached in one row",
                    "Units 20 x 43 ft (estimated); heights from the permit text",
                    "Its place on the site: out/composite/" + fileSafe(shorten(first.at("Ad"), 40)) + "_site.png",
                };
                std::string tag = rowName.substr(0, rowName.find(','));
                writeScene(yard, {yard}, {}, row, bl, "townhome_buildings/" + fileSafe(shorten(first.at("Ad"), 40)) + "_" + fileSafe(tag) + "_building",
                           {shorten(first.at("Ad"), 30) + ", " + tag, typeLabel(BuildingType::Townhome, (int)row.volumes.size())}, id);
            }
        }
    }
    if (m.volumes.empty()) { std::cout << "  nothing placed; skipped\n"; return; }

    std::vector<std::string> labels = {
        shorten(first.at("Ad"), 50) + "  (parcel " + id + ")  COMPOSITE of " + std::to_string(idx.size()) + " permits",
        "Total floor area: " + std::to_string((int)totalArea) + " sq ft in " + std::to_string(m.volumes.size()) + " volumes",
    };
    labels.insert(labels.end(), lines.begin(), lines.end());
    int siteUnits = 0;
    for (int i : idx) siteUnits += classify(rows[i]) == BuildingType::MultiFamily ? apartmentUnitsOf(rows[i])
                                 : classify(rows[i]) == BuildingType::Townhome
                                     ? (int)[&] { int n = 0; for (auto& g : parseUnitGroups(rows[i].at("DofW"), toInt(rows[i].at("Units"), 1), 1)) n += g.count; return n; }()
                                     : std::max(toInt(rows[i].at("Units"), 1), 1);
    // Site context, added last so the townhome-building drawings above stay plain. On a condo
    // site only the permitted units' parcels are skipped: the development's other built units
    // show as gray neighbors.
    std::vector<Ground> under;
    if (CONTEXT_TEST || FINAL_STYLE) {
        std::vector<Polygon> onSite;
        if (siblings.size() > 1) for (auto& v : m.volumes) onSite.push_back(v.base);
        else onSite.push_back(siteFeet);
        under = addSiteContext(id, boxLonLat, siteFeet, siteOrigin, m, onSite);
    }
    writeScene(frameLot, grounds, paved, m, labels, "composite/" + fileSafe(shorten(first.at("Ad"), 40)) + "_site",
               {shorten(first.at("Ad"), 40), "Development  \u00b7  " + std::to_string(idx.size()) + " permits  \u00b7  " +
                                              std::to_string(siteUnits) + " units"}, id, under,
               [&] {
                   std::vector<std::pair<int, const Row*>> permits;
                   for (int i : idx) permits.push_back({i, &rows[i]});
                   return drawingMeta(permits, id, siteUnits, "composite", false);
               }());
}

int main(int argc, char** argv) {
    // --csv=PATH reads another permits file (the site's public/permits/permits_passed.csv)
    std::string csvPath = "detroit_permits-20.csv";
    for (int a = 1; a < argc; a++)
        if (std::string(argv[a]).rfind("--csv=", 0) == 0) csvPath = std::string(argv[a]).substr(6);
    auto rows = readCsv(csvPath);
    ALL_ROWS = &rows;
    std::filesystem::create_directories("out");

    // --final anywhere in the arguments: polished drawings into final/ (then ignored below)
    std::vector<std::string> args;
    for (int a = 1; a < argc; a++) {
        if (std::string(argv[a]) == "--final") FINAL_STYLE = true;
        else if (std::string(argv[a]) == "--scaled") { FINAL_STYLE = true; SCALED_ONLY = true; }
        else if (std::string(argv[a]) == "--true-north") TRUE_NORTH = true;   // no turn toward the viewer (map use)
        else if (std::string(argv[a]) == "--context") { FINAL_STYLE = true; CONTEXT_TEST = true; }
        else if (std::string(argv[a]).rfind("--trees=", 0) == 0) { FINAL_STYLE = CONTEXT_TEST = true; TREE_STYLE = argv[a][8]; }
        else if (std::string(argv[a]).rfind("--margin=", 0) == 0) CONTEXT_MARGIN = std::stod(std::string(argv[a]).substr(9));
        else if (std::string(argv[a]).rfind("--csv=", 0) == 0) continue;   // read above
        else if (std::string(argv[a]).rfind("--out=", 0) == 0) {           // at-scale SVG folder
            SCALED_ROOT = std::string(argv[a]).substr(6);
            if (!SCALED_ROOT.empty() && SCALED_ROOT.back() != '/') SCALED_ROOT += '/';
        }
        else if (std::string(argv[a]) == "--all")                          // every permit row
            for (int i = 0; i < (int)rows.size(); i++) args.push_back(std::to_string(i));
        else args.push_back(argv[a]);
    }
    if (FINAL_STYLE && !TREE_STYLE) TREE_STYLE = 'A';   // polished output: lollipop street trees

    // ./massing --composite : one drawing per parcel that has 2+ permits (grouped by the parcel as the
    // city has it now, so a permit filed under a retired ID joins the others on its current parcel)
    if (!args.empty() && args[0] == "--sheet") { writeSheet(); return 0; }
    if (!args.empty() && args[0] == "--composite") {
        std::map<std::string, std::vector<int>> byParcel;
        for (int i = 0; i < (int)rows.size(); i++) {
            std::string now = currentParcel(rows[i].at("ParcelID"));
            byParcel[now.empty() ? rows[i].at("ParcelID") : now].push_back(i);
        }
        for (auto& [id, idx] : byParcel) {
            if (idx.size() < 2) continue;
            // most units first: the site is named after its largest permit, which also leads its list on the page
            std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) { return toInt(rows[a].at("Units"), 0) > toInt(rows[b].at("Units"), 0); });
            renderSite(rows, idx, id);
        }
        return 0;
    }

    // Count how many permits land on each branch of the logic tree, and remember
    // the row with the most units in each branch (the most telling example to draw).
    std::map<std::string, int> counts, example;
    for (int i = 0; i < (int)rows.size(); i++) {
        std::string name = typeName(classify(rows[i]));
        counts[name]++;
        if (!example.count(name) || toInt(rows[i].at("Units"), 0) > toInt(rows[example[name]].at("Units"), 0))
            example[name] = i;
    }
    std::cout << rows.size() << " permits\n";
    for (auto& [name, n] : counts) std::cout << "  " << name << ": " << n << "\n";

    // Rows given on the command line win; otherwise draw one example per branch.
    std::vector<int> picks;
    for (auto& a : args) picks.push_back(std::atoi(a.c_str()));
    if (picks.empty()) for (auto& [name, i] : example) picks.push_back(i);

    std::map<std::string, int> permitsPerParcel;   // parcels with 2+ permits are shared sites
    for (auto& r : rows) permitsPerParcel[r.at("ParcelID")]++;
    for (int i : picks)
        if (i >= 0 && i < (int)rows.size()) renderPermit(rows[i], i, permitsPerParcel[rows[i].at("ParcelID")] >= 2);
}
