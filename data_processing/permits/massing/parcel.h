#pragma once
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <optional>
#include <regex>
#include <nlohmann/json.hpp>
#include "csv.h"
#include "geometry.h"

// Text -> number, with a fallback for blank or malformed cells ("2.0" -> 2).
inline int toInt(const std::string& s, int fallback) {
    try { return (int)std::lround(std::stod(s)); } catch (...) { return fallback; }
}

// Logic tree v1: pick a building type from the permit's use text and unit count.
//   use text mentions "town", or description says "townhouse" -> Townhome
//   else 3+ units             -> MultiFamily
//   else 1-2 units            -> SingleFamily (a house; covers two-family too)
//   else                      -> Unknown
inline BuildingType classify(const Row& r) {
    std::string use = r.at("New_use"), work = r.at("DofW");
    for (char& c : use) c = (char)std::tolower((unsigned char)c);
    for (char& c : work) c = (char)std::tolower((unsigned char)c);
    int units = toInt(r.at("Units"), 0);

    if (use.find("town") != std::string::npos || work.find("townhouse") != std::string::npos)
        return BuildingType::Townhome;
    if (units >= 3) return BuildingType::MultiFamily;
    if (units >= 1) return BuildingType::SingleFamily;
    return BuildingType::Unknown;
}

// Logic tree, first split: does this permit work on a building that already stands?
// Rehabs, changes of use, and additions do, so they get drawn from the city's existing building
// footprint. (For additions that footprint is the pre-addition outline.)
// A permit typed "New" whose description says "Rehab" (1611 W Euclid) counts as existing work too.
inline bool isExistingWork(const Row& r) {
    const std::string& p = r.at("Permit");
    return p.find("Rehab") != std::string::npos || p.find("Use") != std::string::npos ||
           p.find("Addition") != std::string::npos || r.at("DofW").find("Rehab") != std::string::npos;
}

// A house size stated in the permit text, in feet.
struct Dimensions { double width, length; };   // width faces the street, length runs back

// Read one size like 39'-9" (feet, then optional inches) from a regex match into feet.
inline double feetFrom(const std::smatch& m, int feetGroup, int inchGroup) {
    double ft = std::stod(m[feetGroup].str());
    return m[inchGroup].matched ? ft + std::stod(m[inchGroup].str()) / 12 : ft;
}

// Find an "A x B" size in the description, e.g. 20' x 49', 23' W x 39'-9" L, 70’-8” L x 37’-4” W.
// wantGarage = false: the first size that is NOT followed by "garage" within 20 characters (the house).
// wantGarage = true:  the first size that IS, and says "detached" next to it (e.g. "20’ x 20’
//                     detached garage" or "detached 22’x 22’ Garage"). Attached garages are skipped:
//                     they are part of the house, not a separate building.
// Labeled sizes go where the label says; unlabeled, the narrower side is the width.
inline std::optional<Dimensions> parseDimensions(const std::string& text, bool wantGarage = false) {
    // one size: number, foot mark (' or ’), optional  -inches"  , optional W/L label
    const std::string size = R"((\d+(?:\.\d+)?)\s*(?:'|’)\s*(?:-?\s*(\d+(?:\.\d+)?)\s*(?:"|”|''))?\s*(?:([WwLl])\b)?)";
    static const std::regex pattern(size + R"(\s*[xX]\s*)" + size);
    static const std::regex garage("garage", std::regex::icase);
    static const std::regex detached("detached", std::regex::icase);

    for (std::sregex_iterator it(text.begin(), text.end(), pattern), end; it != end; ++it) {
        const std::smatch& m = *it;
        std::string after = m.suffix().str().substr(0, 20);   // the words right after the size
        if (std::regex_search(after, garage) != wantGarage) continue;
        if (wantGarage) {
            std::string before = m.prefix().str();
            before = before.substr(before.size() > 15 ? before.size() - 15 : 0);   // the words right before
            if (!std::regex_search(before + after, detached)) continue;
        }

        double a = feetFrom(m, 1, 2), b = feetFrom(m, 4, 5);
        char labelA = m[3].matched ? (char)std::toupper(m[3].str()[0]) : ' ';
        char labelB = m[6].matched ? (char)std::toupper(m[6].str()[0]) : ' ';
        if (labelA == 'W' || labelB == 'L') return Dimensions{a, b};
        if (labelA == 'L' || labelB == 'W') return Dimensions{b, a};
        return Dimensions{std::min(a, b), std::max(a, b)};
    }
    return std::nullopt;
}

// Find a stated building size in square feet, e.g. "3123 sq. ft." or "24,746 sq ft" (commas dropped).
// Skips a size followed by "commercial" within 30 characters ("1,271 sq ft Ground Floor Commercial"):
// that is one part of the building, not the whole.
inline std::optional<double> parseSquareFeet(const std::string& text) {
    static const std::regex pattern(R"(([\d,]{3,})\s*(?:sq\.?\s*f|square\s*f|sf\b))", std::regex::icase);
    static const std::regex commercial("commercial", std::regex::icase);
    for (std::sregex_iterator it(text.begin(), text.end(), pattern), end; it != end; ++it) {
        if (std::regex_search(it->suffix().str().substr(0, 30), commercial)) continue;
        std::string digits;
        for (char c : (*it)[1].str()) if (c != ',') digits += c;
        return std::stod(digits);
    }
    return std::nullopt;
}

// Find a unit count written in the description, e.g. "42 Unit", "46-Unit", "23 units".
// Skips "Unit 36" style labels (a number right after "Unit" names one unit, it doesn't count them).
inline std::optional<int> parseUnits(const std::string& text) {
    static const std::regex pattern(R"(\b(\d+)\s*-?\s*units?\b(?!\s*\d))", std::regex::icase);
    std::smatch m;
    if (!std::regex_search(text, m, pattern)) return std::nullopt;
    return std::stoi(m[1].str());
}

// Townhome unit groups written in the description: "(6) New 3 Story & (2) Two Story Townhomes"
// -> {6 units, 3 floors}, {2 units, 2 floors}. With no groups, a single labeled unit ("Unit 36")
// counts as 1 unit; otherwise the units field. `floors` is the fallback height.
inline std::vector<UnitGroup> parseUnitGroups(const std::string& text, int unitsField, int floors) {
    static const std::regex group(R"(\((\d+)\)\s*(?:new\s*)?(one|two|three|four|\d+(?:\.\d+)?)[\s-]*stor)", std::regex::icase);
    static const std::regex oneUnit(R"(\bunit\s+\d)", std::regex::icase);
    std::vector<UnitGroup> groups;
    for (std::sregex_iterator it(text.begin(), text.end(), group), end; it != end; ++it) {
        std::string w = (*it)[2].str();
        for (char& c : w) c = (char)std::tolower((unsigned char)c);
        int f = w == "one" ? 1 : w == "two" ? 2 : w == "three" ? 3 : w == "four" ? 4 : (int)std::ceil(std::stod(w));
        groups.push_back({std::stoi((*it)[1].str()), f});
    }
    if (groups.empty()) groups.push_back({std::regex_search(text, oneUnit) ? 1 : std::max(unitsField, 1), floors});
    return groups;
}

// Find a story count written in the description, e.g. "Two Story", "2-Story", "1.5 Story".
// Fractions round up (1.5 -> 2): a half story is still a level of the building.
inline std::optional<int> parseStories(const std::string& text) {
    static const std::regex pattern(R"(\b(one|two|three|four|\d+(?:\.\d+)?)[\s-]*stor(?:y|ies)\b)", std::regex::icase);
    std::smatch m;
    if (!std::regex_search(text, m, pattern)) return std::nullopt;
    std::string w = m[1].str();
    for (char& c : w) c = (char)std::tolower((unsigned char)c);
    if (w == "one") return 1;
    if (w == "two") return 2;
    if (w == "three") return 3;
    if (w == "four") return 4;
    return (int)std::ceil(std::stod(w));
}

// Only digits, letters, '.' and '-' belong in a parcel ID (some end in a letter: "22047612.002L");
// checking keeps the shell commands below safe (no quotes, spaces or symbols get through).
inline bool safeId(const std::string& id) {
    for (char c : id)
        if (!std::isalnum((unsigned char)c) && c != '.' && c != '-') return false;
    return true;
}

// Stage 1: download a parcel's GeoJSON once into data/, so reruns don't hit the network.
// Returns the file path, or "" if the ID has characters that don't belong in a parcel ID.
inline std::string fetchParcel(const std::string& id) {
    if (!safeId(id)) return "";

    std::string path = "data/" + id + ".json";
    if (!std::filesystem::exists(path)) {
        std::filesystem::create_directories("data");
        std::string url = "https://services2.arcgis.com/qvkbeam7Wirps6zC/ArcGIS/rest/services/"
                          "parcel_file_current/FeatureServer/0/query?where=parcel_id%3D%27" + id +
                          "%27&outFields=parcel_id,address&outSR=4326&f=geojson";
        std::system(("curl -s -o '" + path + "' '" + url + "'").c_str());
    }
    return path;
}

// A parcel ID as a range of 8-digit numbers: "01002210-22" covers 01002210..01002222 (the suffix
// replaces the last digits), "08006494." or "17000017.151" is just 08006494 / 17000017.
inline std::pair<long, long> idRange(const std::string& id) {
    std::string base = id.substr(0, 8);
    for (char c : base) if (!std::isdigit((unsigned char)c)) return {-1, -1};
    long start = std::stol(base), end = start;
    size_t dash = id.find('-');
    if (dash != std::string::npos && dash + 1 < id.size()) {
        std::string suffix = id.substr(dash + 1);
        if (suffix.size() < 8) end = std::stol(base.substr(0, 8 - suffix.size()) + suffix);
    }
    return {start, end};
}

// Fallback for retired parcel IDs (lots split or merged after the permit): take the permit's
// coordinates from the raw permit layer, then download every current parcel within 150 ft.
// Returns the downloaded file (data/<id>_nearby.json), or "" if the permit has no coordinates.
inline std::string fetchNearbyParcels(const std::string& id) {
    if (!safeId(id)) return "";
    std::string path = "data/" + id + "_nearby.json", pointPath = "data/" + id + "_permit.json";
    if (std::filesystem::exists(path)) return path;

    std::string base = "https://services2.arcgis.com/qvkbeam7Wirps6zC/ArcGIS/rest/services/";
    std::system(("curl -s -o '" + pointPath + "' '" + base + "bseed_building_permits/FeatureServer/0/query' "
                 "--data \"where=parcel_id='" + id + "'&outFields=latitude,longitude&returnGeometry=false"
                 "&resultRecordCount=1&f=json\"").c_str());
    std::ifstream in(pointPath);
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.contains("features") || j["features"].empty()) return "";
    auto& a = j["features"][0]["attributes"];
    if (!a["longitude"].is_number() || !a["latitude"].is_number()) return "";

    std::ostringstream point;
    point.precision(12);
    point << a["longitude"].get<double>() << "," << a["latitude"].get<double>();
    std::system(("curl -s -o '" + path + "' '" + base + "parcel_file_current/FeatureServer/0/query' "
                 "--data 'geometry=" + point.str() + "&geometryType=esriGeometryPoint&inSR=4326&outSR=4326"
                 "&spatialRel=esriSpatialRelIntersects&distance=150&units=esriSRUnit_Foot"
                 "&outFields=parcel_id,address&f=geojson'").c_str());
    return path;
}

// Among the nearby parcels, the one whose ID range overlaps the permit's (e.g. permit 01002221.
// is inside current parcel 01002210-22). Returns its outline and sets `foundId`; empty if none.
inline Polygon readMatchingParcel(const std::string& path, const std::string& id, std::string& foundId) {
    std::ifstream in(path);
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.contains("features")) return {};
    auto [lo, hi] = idRange(id);
    for (auto& f : j["features"]) {
        std::string cand = f["properties"]["parcel_id"].is_string() ? f["properties"]["parcel_id"].get<std::string>() : "";
        auto [clo, chi] = idRange(cand);
        if (clo < 0 || chi < lo || clo > hi || f["geometry"].is_null()) continue;
        auto geom = f["geometry"];
        auto ring = (geom["type"] == "Polygon") ? geom["coordinates"][0] : geom["coordinates"][0][0];
        Polygon pts;
        for (auto& c : ring) pts.push_back({c[0].get<double>(), c[1].get<double>()});
        if (pts.size() > 1) pts.pop_back();
        if (pts.size() < 3) continue;
        foundId = cand;
        return pts;
    }
    return {};
}

// One parcel from a multi-parcel download (outline in lon/lat).
struct ParcelRecord { std::string id, address, owner; Polygon outline; };

// Download every condo sibling of a parcel: all IDs sharing its 8-digit base before the '.'
// (06005913.051 -> 06005913.*), into data/<base>_siblings.json.
inline std::string fetchSiblingParcels(const std::string& id) {
    if (!safeId(id) || id.size() < 9) return "";
    std::string base = id.substr(0, 8), path = "data/" + base + "_siblings.json";
    if (std::filesystem::exists(path)) return path;
    std::system(("curl -s -o '" + path + "' 'https://services2.arcgis.com/qvkbeam7Wirps6zC/ArcGIS/rest/services/"
                 "parcel_file_current/FeatureServer/0/query' --data-urlencode \"where=parcel_id LIKE '" + base +
                 ".%'\" --data 'outFields=parcel_id,address&outSR=4326&f=geojson'").c_str());
    return path;
}

// Read every parcel in a downloaded GeoJSON file (outer ring of each).
inline std::vector<ParcelRecord> readParcels(const std::string& path) {
    std::ifstream in(path);
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    std::vector<ParcelRecord> out;
    if (j.is_discarded() || !j.contains("features")) return out;
    for (auto& f : j["features"]) {
        if (f["geometry"].is_null()) continue;
        auto geom = f["geometry"];
        auto ring = (geom["type"] == "Polygon") ? geom["coordinates"][0] : geom["coordinates"][0][0];
        ParcelRecord p;
        p.id = f["properties"]["parcel_id"].is_string() ? f["properties"]["parcel_id"].get<std::string>() : "";
        p.address = f["properties"]["address"].is_string() ? f["properties"]["address"].get<std::string>() : "";
        p.owner = f["properties"].contains("taxpayer_1") && f["properties"]["taxpayer_1"].is_string()
                      ? f["properties"]["taxpayer_1"].get<std::string>() : "";
        for (auto& c : ring) p.outline.push_back({c[0].get<double>(), c[1].get<double>()});
        if (p.outline.size() > 1) p.outline.pop_back();
        if (p.outline.size() >= 3) out.push_back(p);
    }
    return out;
}

// Every parcel within 400 ft of a lot's center, with its owner (taxpayer_1), into
// data/<id>_neighbors.json. Used to find an assembled site: neighbors with the same owner.
inline std::string fetchNeighborParcels(const std::string& id, Point2 centerLonLat) {
    if (!safeId(id)) return "";
    std::string path = "data/" + id + "_neighbors.json";
    if (std::filesystem::exists(path)) return path;
    std::ostringstream point;
    point.precision(12);
    point << centerLonLat.x << "," << centerLonLat.y;
    std::system(("curl -s -o '" + path + "' 'https://services2.arcgis.com/qvkbeam7Wirps6zC/ArcGIS/rest/services/"
                 "parcel_file_current/FeatureServer/0/query' --data 'geometry=" + point.str() +
                 "&geometryType=esriGeometryPoint&inSR=4326&outSR=4326&spatialRel=esriSpatialRelIntersects"
                 "&distance=400&units=esriSRUnit_Foot&outFields=parcel_id,address,taxpayer_1&f=geojson'").c_str());
    return path;
}

// Average gross square feet per unit from a bedroom mix in the description, or 0 if none.
// Reads "24 Studio/1 Bath, 30 1 Bed/1 Bath", "(1 Bed/1 Bath)", "Seven 2 Bed/2 Bath", "7-3 Bed".
// Gross sizes (unit plus its share of halls/stairs): studio 550, 1 bed 700, 2 bed 950, 3 bed 1200.
// Types without a count weigh 1 each.
inline double sqftPerUnitFromMix(const std::string& text) {
    static const std::regex mix(
        R"((?:\b(\d+|one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve)\s*-?\s*)?\b(studio|(?:one|two|three|[123])\s*-?\s*bed))",
        std::regex::icase);
    auto number = [](std::string w) {
        for (char& c : w) c = (char)std::tolower((unsigned char)c);
        const char* words[] = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve"};
        for (int i = 0; i <= 12; i++) if (w == words[i]) return i;
        return std::stoi(w);
    };
    double units = 0, area = 0;
    for (std::sregex_iterator it(text.begin(), text.end(), mix), end; it != end; ++it) {
        std::string type = (*it)[2].str();
        for (char& c : type) c = (char)std::tolower((unsigned char)c);
        int beds = type.rfind("studio", 0) == 0 ? 0 : number(type.substr(0, type.find_first_of(" -b")));
        double size = beds == 0 ? 550 : beds == 1 ? 700 : beds == 2 ? 950 : 1200;
        int count = (*it)[1].matched ? number((*it)[1].str()) : 1;
        units += count;
        area += count * size;
    }
    return units > 0 ? area / units : 0;
}

// The unit's own street address at the start of a description: "AKA 3694 Trumbull Ave, ..." or
// "3685 Lincoln Ave, Unit 67." -> "3694 TRUMBULL" / "3685 LINCOLN" (number + first street word,
// upper case, matching the parcel layer). "" if the description doesn't start with one.
inline std::string parseOwnAddress(const std::string& text) {
    static const std::regex pattern(R"(^\s*(?:AKA\s+)?(\d{3,5})\s+([A-Za-z]+))", std::regex::icase);
    std::smatch m;
    if (!std::regex_search(text, m, pattern)) return "";
    std::string street = m[2].str();
    for (char& c : street) c = (char)std::toupper((unsigned char)c);
    return m[1].str() + " " + street;
}

// A building's name in the description: "(Building 1.02)" or "(Bldg1.03 B, ..." -> "1.02" / "1.03 B".
inline std::string parseBuildingName(const std::string& text) {
    static const std::regex pattern(R"(\(\s*(?:building|bldg\.?)\s*([\d.]+(?:\s*[A-Z]\b)?))", std::regex::icase);
    std::smatch m;
    return std::regex_search(text, m, pattern) ? m[1].str() : "";
}

// Stage 2: read the outer boundary ring of the first feature, in lon/lat degrees.
inline Polygon readLonLat(const std::string& path) {
    std::ifstream in(path);
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);   // false = don't throw on bad JSON
    if (j.is_discarded() || !j.contains("features") || j["features"].empty()) return {};

    auto geom = j["features"][0]["geometry"];
    auto ring = (geom["type"] == "Polygon") ? geom["coordinates"][0]       // Polygon: [ring, holes...]
                                            : geom["coordinates"][0][0];   // MultiPolygon: first piece
    Polygon pts;
    for (auto& c : ring) pts.push_back({c[0].get<double>(), c[1].get<double>()});
    if (pts.size() > 1) pts.pop_back();   // GeoJSON repeats the first corner at the end
    return pts;
}

// Download every building that touches the lot, once, into data/<id>_buildings.json.
// It asks by location because the layer has no parcel-ID index (an ID lookup takes ~24 s).
inline std::string fetchBuildings(const std::string& id, const Polygon& lotLonLat) {
    if (!safeId(id)) return "";
    std::string path = "data/" + id + "_buildings.json";
    if (std::filesystem::exists(path)) return path;

    std::ostringstream ring;   // the lot as Esri JSON: {"rings":[[[lon,lat],...]]}, first corner repeated
    ring.precision(15);
    ring << "{\"rings\":[[";
    for (Point2 p : lotLonLat) ring << "[" << p.x << "," << p.y << "],";
    ring << "[" << lotLonLat[0].x << "," << lotLonLat[0].y << "]]],\"spatialReference\":{\"wkid\":4326}}";

    std::string url = "https://services2.arcgis.com/qvkbeam7Wirps6zC/ArcGIS/rest/services/"
                      "Detroit_Building_Footprints_(Public_Safety)/FeatureServer/0/query";
    std::string form = "geometryType=esriGeometryPolygon&inSR=4326&outSR=4326&spatialRel=esriSpatialRelIntersects"
                       "&outFields=parcelID,bldgType,STORIES,MEDIAN_HGT&f=json";
    std::system(("curl -s -o '" + path + "' '" + url + "' --data '" + form +
                 "' --data-urlencode 'geometry=" + ring.str() + "'").c_str());
    return path;
}

// Read the downloaded buildings, keeping only ones that belong to this lot: the city's parcel ID
// matches, or the building's center sits inside the lot (drops neighbors that merely touch it).
inline std::vector<Building> readBuildings(const std::string& path, const std::string& id, const Polygon& lotLonLat) {
    std::ifstream in(path);
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    std::vector<Building> out;
    if (j.is_discarded() || !j.contains("features")) return out;

    for (auto& f : j["features"]) {
        auto& a = f["attributes"];
        Building b;
        for (auto& c : f["geometry"]["rings"][0]) b.outline.push_back({c[0].get<double>(), c[1].get<double>()});
        if (b.outline.size() > 1) b.outline.pop_back();   // ring repeats its first corner
        bool idMatch = a["parcelID"].is_string() && a["parcelID"].get<std::string>() == id;
        if (b.outline.size() < 3 || !(idMatch || insidePolygon(centerOf(b.outline), lotLonLat))) continue;
        b.accessory = a["bldgType"].is_string() && a["bldgType"].get<std::string>() == "Accessory";
        b.stories  = a["STORIES"].is_number() ? a["STORIES"].get<double>() : 0;
        b.heightFt = a["MEDIAN_HGT"].is_number() ? a["MEDIAN_HGT"].get<double>() : 0;
        out.push_back(b);
    }
    return out;
}

// Stage 3: degrees -> feet, measured from `origin` (the lot's first corner, so lot and
// buildings share one coordinate system).
inline Polygon toFeet(const Polygon& lonlat, Point2 origin) {
    const double feetPerDegLat = 364000;
    double lon0 = origin.x, lat0 = origin.y;
    double feetPerDegLon = feetPerDegLat * std::cos(lat0 * PI / 180);
    Polygon out;
    for (Point2 p : lonlat) out.push_back({(p.x - lon0) * feetPerDegLon, (p.y - lat0) * feetPerDegLat});
    return out;
}

// Stage 4: drop corners less than 1 ft from the previous kept corner (junk vertices).
inline Polygon clean(const Polygon& poly) {
    Polygon out;
    for (Point2 p : poly)
        if (out.empty() || std::hypot(p.x - out.back().x, p.y - out.back().y) >= 1.0) out.push_back(p);
    if (out.size() > 1 && std::hypot(out[0].x - out.back().x, out[0].y - out.back().y) < 1.0) out.pop_back();
    return out;
}
