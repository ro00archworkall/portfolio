// Copy the permit file, keeping only the permits issued in one period. The city map is drawn once per
// period (build.sh), so each map holds exactly the permits the page shows for that period.
//
// build: g++ -std=c++17 -O1 -I../massing filter_dates.cpp -o cache/filter_dates
// usage: cache/filter_dates <permits_passed.csv> <out.csv> ytd | 12m | <from> <to>
//   ytd   1 January of this year to today
//   12m   the past 12 months: one year ago tomorrow, to today
//   from, to   any two dates, year-month-day (used for testing)
// The page (website/src/pages/permits.astro, namedRange) defines the two periods the same way.
#include <ctime>
#include <fstream>
#include <iostream>
#include "csv.h"

// A date as year-month-day text. Text in this form sorts in date order, so dates are compared as text.
static std::string dayText(std::tm t) {
    std::mktime(&t);                          // tidies a date such as "month 0, day 32"
    char buf[11];
    std::strftime(buf, sizeof buf, "%Y-%m-%d", &t);
    return buf;
}

// One CSV field, written back the way it was read: in quotes, with any quote inside doubled.
// (Not named "quoted": the standard library has a std::quoted that the compiler would pick, and it escapes differently.)
static std::string csvField(const std::string& s) {
    std::string out = "\"";
    for (char c : s) { if (c == '"') out += '"'; out += c; }
    return out + "\"";
}

int main(int argc, char** argv) {
    if (argc < 4) { std::cerr << "usage: filter_dates <in.csv> <out.csv> ytd | 12m | <from> <to>\n"; return 1; }
    std::string period = argv[3];

    // 1. The first and last day of the period.
    std::time_t now = std::time(nullptr);
    std::tm today = *std::localtime(&now);
    std::string from, to = dayText(today);
    if (period == "ytd") { std::tm t = today; t.tm_mon = 0; t.tm_mday = 1; from = dayText(t); }
    else if (period == "12m") { std::tm t = today; t.tm_year -= 1; t.tm_mday += 1; from = dayText(t); }
    else if (argc >= 5) { from = argv[3]; to = argv[4]; }
    else { std::cerr << "unknown period: " << period << "\n"; return 1; }

    // 2. Read every row; keep the header and the rows whose issue date is inside the period.
    std::ifstream in(argv[1]);
    std::stringstream buffer;
    buffer << in.rdbuf();
    auto rows = splitCsv(buffer.str());
    if (rows.empty()) { std::cerr << "empty file: " << argv[1] << "\n"; return 1; }
    size_t dateCol = 0;
    while (dateCol < rows[0].size() && rows[0][dateCol] != "IssuedDate") dateCol++;
    if (dateCol == rows[0].size()) { std::cerr << "no IssuedDate column\n"; return 1; }

    std::ofstream out(argv[2]);
    int kept = 0;
    for (size_t r = 0; r < rows.size(); r++) {
        if (r > 0) {
            if (dateCol >= rows[r].size()) continue;
            std::string day = rows[r][dateCol].substr(0, 10);
            if (day < from || day > to) continue;
            kept++;
        }
        for (size_t c = 0; c < rows[r].size(); c++) out << (c ? "," : "") << csvField(rows[r][c]);
        out << "\n";
    }
    std::cout << "filter_dates: " << from << " to " << to << ", " << kept << " of " << rows.size() - 1 << " permits\n";
}
