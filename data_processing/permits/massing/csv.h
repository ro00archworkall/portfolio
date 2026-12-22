#pragma once
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using Row = std::map<std::string, std::string>;   // column name -> value

// Split CSV text into rows of fields, one character at a time. Quoted fields may hold
// commas, line breaks, and doubled quotes (""), so reading line by line would break rows apart.
inline std::vector<std::vector<std::string>> splitCsv(const std::string& text) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool inQuotes = false;
    for (size_t i = 0; i < text.size(); i++) {
        char c = text[i];
        if (inQuotes) {
            if (c == '"' && i + 1 < text.size() && text[i + 1] == '"') { field += '"'; i++; }
            else if (c == '"') inQuotes = false;
            else field += c;
        }
        else if (c == '"')  inQuotes = true;
        else if (c == ',')  { row.push_back(field); field.clear(); }
        else if (c == '\n') { row.push_back(field); field.clear(); rows.push_back(row); row.clear(); }
        else if (c != '\r') field += c;
    }
    if (!field.empty() || !row.empty()) { row.push_back(field); rows.push_back(row); }
    return rows;
}

// Read a CSV file; the first row is the header, every later row becomes name -> value.
inline std::vector<Row> readCsv(const std::string& path) {
    std::ifstream in(path);
    std::stringstream buffer;
    buffer << in.rdbuf();
    auto raw = splitCsv(buffer.str());

    std::vector<Row> rows;
    for (size_t r = 1; r < raw.size(); r++) {
        Row row;
        for (size_t c = 0; c < raw[0].size() && c < raw[r].size(); c++) row[raw[0][c]] = raw[r][c];
        rows.push_back(row);
    }
    return rows;
}
