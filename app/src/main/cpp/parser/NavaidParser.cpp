// NavaidParser.cpp — implementation (Phase E)
//
// CSV columns (app/src/main/assets/ZA-navaids.csv):
//   Ident      (col 0)  — facility designator (e.g. "JSV")
//   Name       (col 1)  — human-readable name (e.g. "TAMBO")
//   Type       (col 2)  — "VOR" / "VOR-DME" / "DME" / "NDB" / "TACAN"
//   LatDD      (col 3)  — signed decimal latitude (north-positive)
//   LonDD      (col 4)  — signed decimal longitude (east-positive)
//   Frequency  (col 5)  — integer kHz (VOR MHz*1000; NDB already kHz)
//
// The CSV is well-formed (no embedded newlines, no quoting in the FA
// region), so a simple comma split is sufficient. We bound every loop
// and every field length to satisfy DO-178C §3.2.

#include "parser/NavaidParser.hpp"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace aviation::parser {

namespace {

constexpr std::size_t kMaxCellBytes = 256;
constexpr std::size_t kMaxCells     = 16;

int findColumn(const std::vector<std::string>& header, const char* name) noexcept {
    for (std::size_t i = 0; i < header.size(); ++i) {
        if (header[i] == name) return static_cast<int>(i);
    }
    return -1;
}

void rtrim(std::string& s) noexcept {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n'
            || std::isspace(static_cast<unsigned char>(s.back())))) {
        s.pop_back();
    }
}

// Copy up to (cap - 1) chars from `src` into `dst`, NUL-terminating.
// src may be shorter than cap (regular strncpy would NUL-pad the rest
// unnecessarily). Used to fill the fixed-size char[] members of
// Navaid.
void copyField(char* dst, std::size_t cap, const std::string& src) noexcept {
    if (cap == 0) return;
    const std::size_t n = src.size() < (cap - 1) ? src.size() : (cap - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

} // namespace

std::vector<Navaid> NavaidParser::parseString(const std::string& csv) noexcept {
    std::vector<Navaid> out;
    out.reserve(64);

    if (csv.empty()) return out;

    std::size_t pos = 0;
    std::string line;
    line.reserve(256);

    // Header row.
    std::vector<std::string> header;
    while (pos <= csv.size() && header.empty()) {
        const std::size_t eol = csv.find('\n', pos);
        if (eol == std::string::npos) {
            line.assign(csv, pos, csv.size() - pos);
            pos = csv.size() + 1; // sentinel: stop after this row
        } else {
            line.assign(csv, pos, eol - pos);
            pos = eol + 1;
        }
        rtrim(line);
        if (line.empty()) continue;
        std::size_t start = 0;
        for (std::size_t i = 0; i <= line.size() && header.size() < kMaxCells; ++i) {
            if (i == line.size() || line[i] == ',') {
                std::string cell = line.substr(start, i - start);
                if (cell.size() > kMaxCellBytes) cell.resize(kMaxCellBytes);
                header.push_back(std::move(cell));
                start = i + 1;
            }
        }
    }
    if (header.empty()) return out;

    const int colIdent = findColumn(header, "Ident");
    const int colName  = findColumn(header, "Name");
    const int colType  = findColumn(header, "Type");
    const int colLat   = findColumn(header, "LatDD");
    const int colLon   = findColumn(header, "LonDD");
    const int colFreq  = findColumn(header, "Frequency");

    if (colIdent < 0 || colLat < 0 || colLon < 0) return out;

    while (pos <= csv.size() && out.size() < kMaxNavaids) {
        const std::size_t eol = csv.find('\n', pos);
        if (eol == std::string::npos) break;
        line.assign(csv, pos, eol - pos);
        rtrim(line);
        pos = eol + 1;
        if (line.empty()) continue;

        std::vector<std::string> cells;
        cells.reserve(header.size());
        std::size_t start = 0;
        for (std::size_t i = 0; i <= line.size() && cells.size() < kMaxCells; ++i) {
            if (i == line.size() || line[i] == ',') {
                std::string cell = line.substr(start, i - start);
                if (cell.size() > kMaxCellBytes) cell.resize(kMaxCellBytes);
                cells.push_back(std::move(cell));
                start = i + 1;
            }
        }
        if (cells.size() < header.size()) continue;

        const std::string& identS = cells[colIdent];
        const std::string& latS   = cells[colLat];
        const std::string& lonS   = cells[colLon];
        if (identS.empty() || latS.empty() || lonS.empty()) continue;

        char* endp = nullptr;
        const double lat = std::strtod(latS.c_str(), &endp);
        if (endp == latS.c_str()) continue;
        const double lon = std::strtod(lonS.c_str(), &endp);
        if (endp == lonS.c_str()) continue;

        Navaid n;
        n.id    = static_cast<std::uint32_t>(out.size());
        n.latDD = lat;
        n.lonDD = lon;
        copyField(n.ident, sizeof(n.ident), identS);
        if (colName >= 0) copyField(n.name, sizeof(n.name), cells[colName]);
        if (colType >= 0) copyField(n.type, sizeof(n.type), cells[colType]);
        if (colFreq >= 0) {
            const std::string& fs = cells[colFreq];
            if (!fs.empty()) {
                n.frequency = static_cast<int>(std::strtol(fs.c_str(), &endp, 10));
                if (endp == fs.c_str()) n.frequency = 0;
            }
        }

        out.push_back(std::move(n));
    }

    return out;
}

std::vector<Navaid> NavaidParser::parseFile(const std::string& path) noexcept {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseString(ss.str());
}

} // namespace aviation::parser
