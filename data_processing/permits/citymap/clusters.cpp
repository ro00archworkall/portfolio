// Clusters, from David's handwritten note (2026-10-21). Step 2 of build.sh (replaced 2_clusters.py).
//
// The idea: draw a circle around a site and grow it one ring (stepFt) at a time. At each ring, test
// whether enough permits, or enough units, are inside. The bar rises with every ring (c, the ring
// counter), so the farther out the circle reaches, the more it must hold: distance and size trade off.
// Two 10-20 unit buildings 100 ft apart can pass where two houses 100 ft apart can't. The circle keeps
// what was inside its largest passing ring. Every site gets its own circle; circles that share a site
// are merged into one cluster.
//
// Settled (2026-10-21): the && belongs to the units test; permits = permit CSV rows (a drawing carries
// its permit count); overlapping circles merge; c counts rings, not passes; the units test also asks
// that what a ring adds be comparable to what the cluster already has (shareOfPresent), so a house
// doesn't join a big building just because the building alone clears the bar.
// The numbers in Rules are first guesses, to be tuned (compare_clusters.py draws the results).
// Distance is between lot edges (edgeDistance = 1; 0 = lot centers, the rule until 2026-12-17). Still open: OPEN-3 which road names a
// merged cluster.
//
// build: g++ -std=c++17 -O1 -I../massing clusters.cpp -o cache/clusters
// usage: cache/clusters cache/drawings_index.json [--out=clusters.json] [name=value ...]   e.g. minUnits=9
// --out writes one entry per cluster, biggest first: id (1 = most units), name (its road), units,
// drawings, new_permits, neighborhoods (most units first), center (mean lon/lat), members (indexes into
// the index), dot (always true: every cluster gets a dot on the map; lone sites are left out).
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include "nlohmann/json.hpp"

using Ring = std::vector<std::pair<double, double>>;   // a lot outline, ground feet

struct Site {             // one drawing on the map: a building, or one site drawn as a whole
    std::string address, street, nbhd;
    double x, y;          // lot center, ground feet
    int units, permits;
    std::vector<Ring> lots;
    double lon, lat;      // lot center, degrees (for the map)
    bool isNew;           // new construction (not a renovation)
};

// Shortest distance from point p to the segment a-b.
double toSegment(std::pair<double, double> p, std::pair<double, double> a, std::pair<double, double> b) {
    double dx = b.first - a.first, dy = b.second - a.second, len2 = dx * dx + dy * dy;
    double t = len2 == 0 ? 0 : std::clamp(((p.first - a.first) * dx + (p.second - a.second) * dy) / len2, 0.0, 1.0);
    return std::hypot(p.first - a.first - t * dx, p.second - a.second - t * dy);
}

// Gap between two sites' lots, edge to edge (0 when they touch; lot corners checked against the other's sides).
double edgeGap(const Site& a, const Site& b) {
    double best = 1e18;
    for (auto& ra : a.lots) for (auto& rb : b.lots)
        for (auto [from, to] : {std::pair{&ra, &rb}, std::pair{&rb, &ra}})
            for (auto& p : *from)
                for (size_t k = 0; k < to->size(); k++) best = std::min(best, toSegment(p, (*to)[k], (*to)[(k + 1) % to->size()]));
    return best;
}

// The numbers behind the note, in one place so they can be tuned. With c = the ring number (0 for the
// first ring, 1 for the next, ...), the ring passes when
//     permits > minPermits + permitsPerRing * c
//  OR (units > minUnits + unitsPerRing * c  AND  permits > supportPermits + supportPerRing * c
//      AND the smaller of (added, present) units >= shareOfPresent * the larger)
// present = the center site plus what the last passing ring accepted; added = the rest of the circle.
// Both ways round, so it holds whichever site the circle starts from (a house's circle reaching a big
// building is judged the same as the building's circle reaching the house).
// The per-ring numbers are per stepFt: changing stepFt changes how fast the bar rises with distance.
struct Rules {
    double stepFt = 25;          // ring width: how much the circle grows each time (the first ring is one step)
    double maxRadiusFt = 450;    // the largest circle
    double minPermits = 2;       // permits test, first ring: more than this many permits inside (3+)
    double permitsPerRing = 0.4; //   raised by this much per ring (houses about one lot apart keep joining)
    double minUnits = 9;         // units test, first ring: more than this many units inside (10+)
    double unitsPerRing = 4;     //   raised by this much per ring
    double supportPermits = 0;   // the units test also needs more than this many permits inside (off at 0 / 0)
    double supportPerRing = 0;   //   raised by this much per ring
    double edgeDistance = 1;     // 1: distance between lot edges; 0: between lot centers. Edges since 2026-12-17:
                                 //   a 400 ft lot's center is far from everything at its ends, which kept
                                 //   325 Smith St (next door to a member) out of the Smith St cluster
    double shareOfPresent = 0.15;// the smaller of (added, present) units must be at least this share of the larger
                                 //   (0.15: what joins is at least about a seventh of what is already there)
};

struct Cluster {
    std::string name;
    std::vector<int> members;   // indexes into the sites list
};

// "1510 Holcomb St" -> "Holcomb St"
std::string streetOf(const std::string& address) {
    size_t sp = address.find(' ');
    return sp == std::string::npos ? address : address.substr(sp + 1);
}

// The note, for one center site: the sites its circle gathers (empty if no circle size ever passes).
std::vector<int> grow(const std::vector<Site>& sites, const std::vector<std::vector<double>>& dist, int seed,
                      const Rules& rule) {
    std::vector<int> members;
    int c = 0;                                                    // ring counter
    for (double r = rule.stepFt; r <= rule.maxRadiusFt; r += rule.stepFt, c++) {
        int permits = 0, units = 0;
        std::vector<int> inside;
        for (int k = 0; k < (int)sites.size(); k++) {
            if (dist[seed][k] > r) continue;
            permits += sites[k].permits;
            units += sites[k].units;
            inside.push_back(k);
        }
        bool enoughPermits = permits > rule.minPermits + rule.permitsPerRing * c;
        int present = 0;                                          // units already in: the center, plus accepted sites
        for (int k : members) present += sites[k].units;
        if (members.empty()) present = sites[seed].units;
        int added = units - present;                              // (accepted sites all sit inside the circle)
        bool comparable = added == 0 ||                           // nothing new: the center alone is judged on the bar
                          std::min(added, present) >= rule.shareOfPresent * std::max(added, present);
        bool enoughUnits = units > rule.minUnits + rule.unitsPerRing * c &&
                           permits > rule.supportPermits + rule.supportPerRing * c && comparable;
        if (enoughPermits || enoughUnits) members = inside;      // add the permits that contributed
        // else: continue to the next ring; it must pass a higher bar
    }
    return members;
}

// Merging: sites that end up in the same circle share a group (union-find: each site points toward a
// representative site of its group; joining two groups points one representative at the other).
int root(std::vector<int>& parent, int i) {
    while (parent[i] != i) i = parent[i] = parent[parent[i]];
    return i;
}

int main(int argc, char** argv) {
    if (argc < 2) { std::cerr << "usage: clusters <drawings_index.json> [name=value ...]\n"; return 1; }
    Rules rules;   // the defaults above, unless set on the command line (name=value)
    std::vector<std::pair<std::string, double*>> knobs = {
        {"stepFt", &rules.stepFt}, {"maxRadiusFt", &rules.maxRadiusFt},
        {"minPermits", &rules.minPermits}, {"permitsPerRing", &rules.permitsPerRing},
        {"minUnits", &rules.minUnits}, {"unitsPerRing", &rules.unitsPerRing},
        {"supportPermits", &rules.supportPermits}, {"supportPerRing", &rules.supportPerRing},
        {"shareOfPresent", &rules.shareOfPresent}, {"edgeDistance", &rules.edgeDistance}};
    std::string outPath;
    for (int a = 2; a < argc; a++) {
        std::string arg = argv[a];
        if (arg.rfind("--out=", 0) == 0) { outPath = arg.substr(6); continue; }
        size_t eq = arg.find('=');
        auto knob = std::find_if(knobs.begin(), knobs.end(), [&](auto& k) { return k.first == arg.substr(0, eq); });
        if (eq == std::string::npos || knob == knobs.end()) { std::cerr << "unknown setting: " << arg << "\n"; return 1; }
        *knob->second = std::stod(arg.substr(eq + 1));
    }
    nlohmann::json index = nlohmann::json::parse(std::ifstream(argv[1]));

    const double FT_PER_DEG_LAT = 364000, LAT0 = 42.36;          // same flat-feet conversion as massing/parcel.h
    std::vector<Site> sites;
    for (auto& d : index) {
        double lon = d["lonlat"][0], lat = d["lonlat"][1];
        sites.push_back({d["address"], streetOf(d["address"]), d["nbhd"],
                         lon * FT_PER_DEG_LAT * std::cos(LAT0 * M_PI / 180), lat * FT_PER_DEG_LAT,
                         d["units"], d["n_permits"], {}, lon, lat, d["kind"] == "new"});
        for (auto& ring : d["lots"]) {
            Ring feet;
            for (auto& q : ring) feet.push_back({(double)q[0] * FT_PER_DEG_LAT * std::cos(LAT0 * M_PI / 180),
                                                 (double)q[1] * FT_PER_DEG_LAT});
            sites.back().lots.push_back(feet);
        }
    }
    std::vector<std::vector<double>> dist(sites.size(), std::vector<double>(sites.size(), 0));   // every pair, once
    for (int i = 0; i < (int)sites.size(); i++)
        for (int j = i + 1; j < (int)sites.size(); j++)
            dist[i][j] = dist[j][i] = rules.edgeDistance ? edgeGap(sites[i], sites[j])
                                                         : std::hypot(sites[i].x - sites[j].x, sites[i].y - sites[j].y);

    // 1. every site gets its own circle; 2. circles that share a site merge
    std::vector<int> parent(sites.size());
    for (int i = 0; i < (int)sites.size(); i++) parent[i] = i;
    std::vector<bool> inCluster(sites.size(), false);
    for (int seed = 0; seed < (int)sites.size(); seed++) {
        std::vector<int> members = grow(sites, dist, seed, rules);
        for (int k : members) { inCluster[k] = true; parent[root(parent, k)] = root(parent, members[0]); }
    }

    // 3. collect each group
    std::vector<Cluster> clusters;
    std::vector<int> slot(sites.size(), -1);                       // group representative -> its cluster
    for (int k = 0; k < (int)sites.size(); k++) {
        if (!inCluster[k]) continue;
        int r = root(parent, k);
        if (slot[r] < 0) { slot[r] = clusters.size(); clusters.push_back({}); }
        clusters[slot[r]].members.push_back(k);
    }
    // A cluster is at least 2 buildings (2 permits): one building, however large, is not a cluster
    // (it stays a plain dot on the map). A site drawn as a whole with several permits counts as several.
    clusters.erase(std::remove_if(clusters.begin(), clusters.end(), [&](const Cluster& cl) {
        int permits = 0;
        for (int k : cl.members) permits += sites[k].permits;
        return permits < 2;
    }), clusters.end());
    for (auto& cl : clusters) {                                   // OPEN-3: named after its biggest site's road
        int big = cl.members[0];
        for (int k : cl.members) if (sites[k].units > sites[big].units) big = k;
        cl.name = sites[big].street;
    }

    for (auto& cl : clusters) {
        int units = 0, permits = 0;
        for (int k : cl.members) { units += sites[k].units; permits += sites[k].permits; }
        std::cout << sites[cl.members[0]].nbhd << " >> " << cl.name << " Cluster: " << units << " units, "
                  << permits << " permits, " << cl.members.size() << " sites\n";
    }
    std::cout << clusters.size() << " clusters\n";

    if (!outPath.empty()) {                                       // for the map (map.cpp) and the viewing aids
        nlohmann::json out = nlohmann::json::array();
        for (auto& cl : clusters) {
            int units = 0, newPermits = 0;
            double lon = 0, lat = 0;
            std::vector<std::pair<std::string, int>> hoods;           // neighborhood, its units here
            for (int k : cl.members) {
                const Site& s = sites[k];
                units += s.units;
                if (s.isNew) newPermits += s.permits;
                lon += s.lon / cl.members.size(); lat += s.lat / cl.members.size();
                auto h = std::find_if(hoods.begin(), hoods.end(), [&](auto& p) { return p.first == s.nbhd; });
                if (h == hoods.end()) hoods.push_back({s.nbhd, s.units}); else h->second += s.units;
            }
            std::stable_sort(hoods.begin(), hoods.end(), [](auto& a, auto& b) { return a.second > b.second; });
            nlohmann::json names = nlohmann::json::array();
            for (auto& h : hoods) names.push_back(h.first);
            out.push_back({{"name", cl.name}, {"units", units}, {"drawings", cl.members.size()},
                           {"new_permits", newPermits}, {"neighborhoods", names}, {"center", {lon, lat}},
                           {"members", cl.members}, {"dot", true}});
        }
        std::stable_sort(out.begin(), out.end(), [](const nlohmann::json& a, const nlohmann::json& b) {
            return a["units"] != b["units"] ? a["units"] > b["units"] : a["drawings"] > b["drawings"];
        });
        for (size_t i = 0; i < out.size(); i++) out[i]["id"] = i + 1;
        std::ofstream(outPath) << out.dump(1);
    }
}
