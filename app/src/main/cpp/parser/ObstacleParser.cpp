// ObstacleParser.cpp — implementation (M3 / Step 3)
//
// Satisfies: O-FR-03
//
// SACAA obstacle CSV columns (relevant subset):
//   Type       (col 1)
//   CAA_ID     (col 2)
//   SiteName   (col 3)
//   Status     (col 5)
//   LAT_DD     (col 9)  — signed decimal latitude
//   LONG_DD    (col 10) — signed decimal longitude
//   SiteELEVm  (col 11)
//   HGTm       (col 14)
//
// Well-formed (no embedded newlines, no quoting in the June 2026
// export), so a simple comma split is sufficient. We still bound every
// loop and every field length to satisfy DO-178C §3.2.

#include "parser/ObstacleParser.hpp"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace aviation::parser {

namespace {
constexpr std::size_t kMaxCellBytes = 256;
constexpr std::size_t kMaxCells     = 64;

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
} // namespace

std::vector<Obstacle> ObstacleParser::parseString(const std::string& csv) noexcept {
    std::vector<Obstacle> out;
    out.reserve(8192);

    std::size_t pos = 0;
    std::string line;
    line.reserve(1024);

    std::vector<std::string> header;
    while (pos <= csv.size() && header.empty()) {
        const std::size_t eol = csv.find('\n', pos);
        if (eol == std::string::npos) {
            line.assign(csv, pos, csv.size() - pos);
        } else {
            line.assign(csv, pos, eol - pos);
        }
        rtrim(line);
        pos = (eol == std::string::npos) ? csv.size() : eol + 1;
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

    const int colType   = findColumn(header, "Type");
    const int colId     = findColumn(header, "CAA_ID");
    const int colName   = findColumn(header, "SiteName");
    const int colStatus = findColumn(header, "Status");
    const int colLat    = findColumn(header, "LAT_DD");
    const int colLon    = findColumn(header, "LONG_DD");
    const int colElev   = findColumn(header, "SiteELEVm");
    const int colHgt    = findColumn(header, "HGTm");

    if (colLat < 0 || colLon < 0) return out;

    while (pos <= csv.size() && out.size() < kMaxObstacles) {
        const std::size_t eol = csv.find('\n', pos);
        if (eol == std::string::npos) break;
        const std::size_t end = eol;
        line.assign(csv, pos, end - pos);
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

        const std::string& latS = cells[colLat];
        const std::string& lonS = cells[colLon];
        if (latS.empty() || lonS.empty()) continue;

        char* endp = nullptr;
        const double lat = std::strtod(latS.c_str(), &endp);
        if (endp == latS.c_str()) continue;
        const double lon = std::strtod(lonS.c_str(), &endp);
        if (endp == lonS.c_str()) continue;

        Obstacle ob;
        if (colType   >= 0) ob.type   = cells[colType];
        if (colId     >= 0) ob.id     = cells[colId];
        if (colName   >= 0) ob.name   = cells[colName];
        if (colStatus >= 0) ob.status = cells[colStatus];
        ob.latDD   = lat;
        ob.lonDD   = lon;
        if (colElev >= 0) ob.elevM   = std::strtod(cells[colElev].c_str(), &endp);
        if (colHgt  >= 0) ob.heightM = std::strtod(cells[colHgt].c_str(),  &endp);

        out.push_back(std::move(ob));
    }

    return out;
}

std::vector<Obstacle> ObstacleParser::parseFile(const std::string& path) noexcept {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseString(ss.str());
}

} // namespace aviation::parser