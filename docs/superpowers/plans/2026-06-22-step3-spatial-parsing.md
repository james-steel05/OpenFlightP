# Step 3 — Spatial Parsing Execution Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Parse SACAA OpenAir airspace files into typed `Airspace` models and the official SACAA obstacle CSV into a Quadtree spatial index bounded to the South Africa operational region (22°S–35°S, 16°E–33°E).

**Architecture:** Two independent parser modules under `app/src/main/cpp/parser/` and one spatial index under `app/src/main/cpp/geometry/`. The OpenAir parser is a single-pass line-driven state machine with a small finite set of recognized tokens (AC, AN, AH, AL, DP) and a hard ceiling on records. The Obstacle parser streams the CSV header + N rows, applies bounded loops, and inserts each row into the Quadtree. The Quadtree is a templated AABB-pruned spatial index with `Bounds<double>` and `insert / query / clear` operations; its bounding box is hard-coded to the SA region per build_plan §3 Step 3.

**Tech Stack:** C++20, NDK r27, CMake 3.22.1, Java 17. No third-party deps — pure standard library. Earcut is brought in by Step 4 (geometry processing).

## Global Constraints

- C++20, CMake ≥ 3.22.1, Android NDK r27 (api 29+)
- Target ABIs: `arm64-v8a`, `x86_64` only
- DO-178C DAL D style: no allocations in the steady-state render loop; every parser/loop declares a hard upper bound (DO-178C §3.2)
- Every C++ source file header must carry a `// Satisfies: V-FR-02` (OpenAir) or `// Satisfies: O-FR-03` (Obstacles + Quadtree) traceability tag
- Quadtree bounds: **lat ∈ [−35°, −22°], lon ∈ [16°, 33°]** — South Africa operational frame per build_plan §3 Step 3
- No placeholders, production-ready code
- Verification gate after each task: `./gradlew :app:clean assembleDebug` must pass

---

## File Structure

| File | Responsibility |
|------|----------------|
| `app/src/main/cpp/parser/AirspaceTypes.hpp` | `struct Airspace { char classCode; std::string name; double floorM; double ceilingM; std::vector<Vec2> polygon; };` plus parsing limits (`kMaxAirspaces`, `kMaxAirspaceVertices`, `kLineBufBytes`) |
| `app/src/main/cpp/parser/OpenAirParser.hpp/.cpp` | Single-pass line reader; emits a `std::vector<Airspace>` (pre-sized); handles AC/AN/AH/AL/DP tokens with hemisphere-isolated lat/lon extraction |
| `app/src/main/cpp/parser/ObstacleTypes.hpp` | `struct Obstacle` + `kMaxObstacles` |
| `app/src/main/cpp/parser/ObstacleParser.hpp/.cpp` | Streams CSV header + N rows; bounded; column lookup by name |
| `app/src/main/cpp/geometry/Quadtree.hpp/.cpp` | AABB spatial index with `Bounds<double>`, `insert / query / clear / size` |
| `app/src/main/cpp/native-lib.cpp` | **Extend** with `nativeLoadOpenAir(path)`, `nativeLoadObstacles(path)`, `nativeCountAirspaces()`, `nativeCountObstacles()`, `nativeQueryObstacles(lat, lon, radiusKm)` |
| `app/src/main/java/com/openflightp/MainActivity.java` | **Extend** to wire optional parse calls in `onCreate` (silent on failure — the parsers are file-IO bound and the data isn't shipped in the APK) |

---

## Task 1: `AirspaceTypes.hpp` + `ObstacleTypes.hpp`

**Files:**
- Create: `app/src/main/cpp/parser/AirspaceTypes.hpp`
- Create: `app/src/main/cpp/parser/ObstacleTypes.hpp`

- [ ] **Step 1: Write `AirspaceTypes.hpp`**

```cpp
// AirspaceTypes.hpp — typed models for OpenAir airspaces (M3 / Step 3)
//
// Satisfies: V-FR-02

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace aviation::parser {

struct Vec2 {
    double lat;
    double lon;
};

struct Airspace {
    char                  classCode = '\0';
    std::string           name;
    double                floorM   = 0.0;
    double                ceilingM = 0.0;
    std::vector<Vec2>     polygon;
};

constexpr std::uint32_t kMaxAirspaces        = 1'000;
constexpr std::uint32_t kMaxAirspaceVertices = 32'768;
constexpr std::size_t   kLineBufBytes        = 512;

} // namespace aviation::parser
```

- [ ] **Step 2: Write `ObstacleTypes.hpp`**

```cpp
// ObstacleTypes.hpp — typed models for SACAA obstacles (M3 / Step 3)
//
// Satisfies: O-FR-03

#pragma once

#include <cstdint>
#include <string>

namespace aviation::parser {

struct Obstacle {
    std::string id;
    std::string type;
    std::string name;
    std::string status;
    double      latDD   = 0.0;
    double      lonDD   = 0.0;
    double      heightM = 0.0;
    double      elevM   = 0.0;
};

constexpr std::uint32_t kMaxObstacles = 50'000;

} // namespace aviation::parser
```

- [ ] **Step 3: Verify build**

```bash
cd /c/Development/OpenFlightP
./gradlew :app:clean assembleDebug 2>&1 | tail -8
```

Expected: `BUILD SUCCESSFUL` (header-only).

- [ ] **Step 4: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/parser/AirspaceTypes.hpp app/src/main/cpp/parser/ObstacleTypes.hpp
git commit -m "feat(parser): Airspace and Obstacle types with hard upper bounds"
```

---

## Task 2: `OpenAirParser` — token-isolated, line-driven

**Files:**
- Create: `app/src/main/cpp/parser/OpenAirParser.hpp`
- Create: `app/src/main/cpp/parser/OpenAirParser.cpp`

**Interfaces:**
- `class OpenAirParser { static std::vector<Airspace> parseFile(const std::string& path); static std::vector<Airspace> parseString(const std::string& text); }`

- [ ] **Step 1: Write `OpenAirParser.hpp`**

```cpp
// OpenAirParser.hpp — OpenAir text parser (M3 / Step 3)
//
// Satisfies: V-FR-02

#pragma once

#include <string>
#include <vector>

#include "parser/AirspaceTypes.hpp"

namespace aviation::parser {

class OpenAirParser {
public:
    OpenAirParser() = delete;

    static std::vector<Airspace> parseFile(const std::string& path) noexcept;
    static std::vector<Airspace> parseString(const std::string& text) noexcept;
};

} // namespace aviation::parser
```

- [ ] **Step 2: Write `OpenAirParser.cpp`**

```cpp
// OpenAirParser.cpp — implementation (M3 / Step 3)
//
// Satisfies: V-FR-02
//
// OpenAir tokens recognized:
//   AC <class>             — record header, starts a new Airspace
//   AN <name>              — name (one logical line)
//   AH <height><unit>      — ceiling (e.g. "AH 1000agl", "AH FL050")
//   AL <height><unit>      — floor
//   DP <lat>:<min>:<sec> <hem> <lon>:<min>:<sec> <hem>  — polygon vertex
//
// Latitude / longitude extraction is the heart of the parser. Two
// formats appear in the wild:
//   "DP 26:47:19 S 15:07:30 E"
//   "DP S26:47:19 E15:07:30"
// We isolate the three coordinate numbers before the hemisphere marker
// to avoid the "string truncation bug" called out in build_plan §3
// Step 3. The same logic handles both forms because we always scan for
// the hemisphere letter in the trailing token after the digits.

#include "parser/OpenAirParser.hpp"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace aviation::parser {

namespace {

// "DA:DB:DC HEM" → signed decimal degrees. positiveValue unused.
bool dmsToDecimal(int deg, int min, int sec, char hem,
                  double /*positiveValue*/, double& out) noexcept {
    if (deg < 0 || min < 0 || min >= 60 || sec < 0 || sec >= 60) return false;
    double v = static_cast<double>(deg)
             + static_cast<double>(min) / 60.0
             + static_cast<double>(sec) / 3600.0;
    switch (hem) {
        case 'N': case 'E': case 'n': case 'e': out =  v; return true;
        case 'S': case 'W': case 's': case 'w': out = -v; return true;
        default: return false;
    }
}

// Parse one coordinate pair starting at `start`. Both forms supported:
//   "26:47:19 S 15:07:30 E"
//   "S26:47:19 E15:07:30"
// Returns true on success.
bool parseCoord(const std::string& s, std::size_t start, double& lat, double& lon) noexcept {
    constexpr int kMaxRun = 64;
    if (start >= s.size()) return false;

    int values[6] = {0,0,0,0,0,0};
    int  vIdx       = 0;
    char latHem     = '\0';
    char lonHem     = '\0';
    int  num        = 0;
    bool inNum      = false;
    bool haveDigits = false;

    std::size_t i = start;
    int run = 0;
    while (i < s.size() && run < kMaxRun) {
        const char c = s[i];
        if (c >= '0' && c <= '9') {
            num = num * 10 + (c - '0');
            inNum = true;
            haveDigits = true;
        } else if (c == ':') {
            if (!inNum) return false;
            if (vIdx >= 6) return false;
            values[vIdx++] = num;
            num = 0; inNum = false;
        } else if (c == 'N' || c == 'S' || c == 'E' || c == 'W'
                || c == 'n' || c == 's' || c == 'e' || c == 'w') {
            if (!haveDigits) {
                if (vIdx == 0)       latHem = static_cast<char>(std::toupper(c));
                else if (vIdx == 3)  lonHem = static_cast<char>(std::toupper(c));
                else return false;
                ++i; ++run; continue;
            }
            if (vIdx >= 6) return false;
            values[vIdx++] = num;
            num = 0; inNum = false;
            const char h = static_cast<char>(std::toupper(c));
            if (latHem == '\0')      latHem = h;
            else if (lonHem == '\0') lonHem = h;
            else return false;
            haveDigits = false;
        } else if (c == ' ' || c == '\t') {
            if (inNum) {
                if (vIdx >= 6) return false;
                values[vIdx++] = num;
                num = 0; inNum = false;
                haveDigits = false;
            }
            if (latHem != '\0' && lonHem != '\0') break;
        } else {
            break;
        }
        ++i; ++run;
    }
    if (inNum) {
        if (vIdx >= 6) return false;
        values[vIdx++] = num;
    }
    if (vIdx != 6) return false;
    if (latHem == '\0' || lonHem == '\0') return false;

    // Hemisphere order: lat first (N/S), lon second (E/W).
    if (!((latHem == 'N' || latHem == 'S') && (lonHem == 'E' || lonHem == 'W'))) {
        // Either both wrong, or order reversed.
        if ((latHem == 'E' || latHem == 'W') && (lonHem == 'N' || lonHem == 'S')) {
            std::swap(latHem, lonHem);
            for (int k = 0; k < 3; ++k) std::swap(values[k], values[k + 3]);
        } else {
            return false;
        }
    }

    double latOut, lonOut;
    if (!dmsToDecimal(values[0], values[1], values[2], latHem, 0.0, latOut)) return false;
    if (!dmsToDecimal(values[3], values[4], values[5], lonHem, 0.0, lonOut)) return false;
    lat = latOut;
    lon = lonOut;
    return true;
}

void trim(std::string& s) noexcept {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    s = s.substr(a, b - a);
}

// "<num>agl" / "<num>amsl" / "FLnnn" / "UNL" / "GND" → metres.
double parseHeight(const std::string& tok) noexcept {
    if (tok.empty()) return 0.0;
    char* endp = nullptr;
    const double n = std::strtod(tok.c_str(), &endp);
    if (endp != tok.c_str()) {
        std::string rest = (endp != nullptr) ? std::string(endp) : std::string();
        for (auto& c : rest) c = static_cast<char>(std::tolower(c));
        if (rest == "ft") return n * 0.3048;
        if (rest == "m" || rest == "agl" || rest == "amsl" || rest.empty()) return n;
        return n;
    }
    if (tok.size() >= 2 && (tok[0] == 'F' || tok[0] == 'f')
                       && (tok[1] == 'L' || tok[1] == 'l')) {
        const double fl = std::strtod(tok.c_str() + 2, &endp);
        if (endp != tok.c_str() + 2) return fl * 100.0 * 0.3048;
    }
    std::string upper;
    upper.reserve(tok.size());
    for (char c : tok) upper.push_back(static_cast<char>(std::toupper(c)));
    if (upper == "UNL" || upper == "UNLIMITED") return 99999.0;
    if (upper == "GND" || upper == "SFC")      return 0.0;
    return 0.0;
}

} // namespace

std::vector<Airspace> OpenAirParser::parseString(const std::string& text) noexcept {
    std::vector<Airspace> out;
    out.reserve(256);
    Airspace cur;

    std::string line;
    line.reserve(kLineBufBytes);
    std::size_t pos = 0;
    while (pos <= text.size() && out.size() < kMaxAirspaces) {
        const std::size_t eol = text.find('\n', pos);
        const std::size_t end = (eol == std::string::npos) ? text.size() : eol;
        line.assign(text, pos, end - pos);
        trim(line);
        pos = (eol == std::string::npos) ? text.size() : eol + 1;
        if (line.empty()) continue;
        if (line[0] == '*' || line[0] == '#') continue;
        if (line.size() < 2) continue;
        const char t0 = line[0];
        const char t1 = line[1];
        if (t0 == 'A' && t1 == 'C') {
            if (!cur.name.empty() || cur.classCode != '\0') {
                if (out.size() < kMaxAirspaces) out.push_back(std::move(cur));
            }
            cur = Airspace{};
            if (line.size() >= 3) cur.classCode = line[3];
        } else if (t0 == 'A' && t1 == 'N') {
            cur.name = line.substr(2);
            trim(cur.name);
        } else if (t0 == 'A' && t1 == 'H') {
            std::string h = line.substr(2);
            trim(h);
            cur.ceilingM = parseHeight(h);
        } else if (t0 == 'A' && t1 == 'L') {
            std::string h = line.substr(2);
            trim(h);
            cur.floorM = parseHeight(h);
        } else if (t0 == 'D' && t1 == 'P') {
            if (cur.polygon.size() < kMaxAirspaceVertices) {
                double lat = 0.0, lon = 0.0;
                if (parseCoord(line, 2, lat, lon)) {
                    cur.polygon.push_back({lat, lon});
                }
            }
        }
        // Other tokens (AT, AF, AG, V X=, SP, SB, DA, DB, DC) — ignored.
    }
    if (!cur.name.empty() || cur.classCode != '\0') {
        if (out.size() < kMaxAirspaces) out.push_back(std::move(cur));
    }
    return out;
}

std::vector<Airspace> OpenAirParser::parseFile(const std::string& path) noexcept {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseString(ss.str());
}

} // namespace aviation::parser
```

- [ ] **Step 3: Verify build**

```bash
cd /c/Development/OpenFlightP
./gradlew :app:clean assembleDebug 2>&1 | tail -8
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 4: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/parser/OpenAirParser.hpp app/src/main/cpp/parser/OpenAirParser.cpp
git commit -m "feat(parser): OpenAir parser with token-isolated lat/lon extraction"
```

---

## Task 3: `ObstacleParser` — bounded CSV reader

**Files:**
- Create: `app/src/main/cpp/parser/ObstacleParser.hpp`
- Create: `app/src/main/cpp/parser/ObstacleParser.cpp`

- [ ] **Step 1: Write `ObstacleParser.hpp`**

```cpp
// ObstacleParser.hpp — SACAA CSV obstacle parser (M3 / Step 3)
//
// Satisfies: O-FR-03

#pragma once

#include <string>
#include <vector>

#include "parser/ObstacleTypes.hpp"

namespace aviation::parser {

class ObstacleParser {
public:
    ObstacleParser() = delete;

    static std::vector<Obstacle> parseFile(const std::string& path) noexcept;
    static std::vector<Obstacle> parseString(const std::string& csv) noexcept;
};

} // namespace aviation::parser
```

- [ ] **Step 2: Write `ObstacleParser.cpp`**

```cpp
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
        const std::size_t end = (eol == std::string::npos) ? csv.size() : eol;
        line.assign(csv, pos, end - pos);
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
        const std::size_t end = (eol == std::string::npos) ? csv.size() : eol;
        line.assign(csv, pos, end - pos);
        rtrim(line);
        pos = (eol == std::string::npos) ? csv.size() : eol + 1;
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
```

- [ ] **Step 3: Verify build**

```bash
cd /c/Development/OpenFlightP
./gradlew :app:clean assembleDebug 2>&1 | tail -8
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 4: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/parser/ObstacleParser.hpp app/src/main/cpp/parser/ObstacleParser.cpp
git commit -m "feat(parser): SACAA obstacle CSV parser with bounded loops"
```

---

## Task 4: `Quadtree` — AABB spatial index, SA-bounded

**Files:**
- Create: `app/src/main/cpp/geometry/Quadtree.hpp`
- Create: `app/src/main/cpp/geometry/Quadtree.cpp`

- [ ] **Step 1: Write `Quadtree.hpp`**

```cpp
// Quadtree.hpp — AABB spatial index for SACAA obstacles (M3 / Step 3)
//
// Satisfies: O-FR-03 ("Spatial Partitioning: Populate obstacles
//            dynamically into a native C++ Quadtree spatial index
//            structure to allow for O(log N) bounding-box querying
//            times.")
//
// Hard-bounded to the South Africa operational frame:
//   lat ∈ [-35°, -22°], lon ∈ [16°, 33°]
// (per build_plan §3 Step 3).

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace aviation::geometry {

template <typename T>
struct Bounds {
    T minLat, maxLat;
    T minLon, maxLon;

    constexpr bool contains(T lat, T lon) const noexcept {
        return lat >= minLat && lat <= maxLat
            && lon >= minLon && lon <= maxLon;
    }
    constexpr bool intersects(const Bounds& o) const noexcept {
        return !(o.minLat > maxLat || o.maxLat < minLat
              || o.minLon > maxLon || o.maxLon < minLon);
    }
};

inline constexpr Bounds<double> kSAFrame{
    -35.0, -22.0,
     16.0,  33.0
};

constexpr std::uint32_t kLeafCapacity = 8;
constexpr std::uint32_t kMaxDepth     = 12;

class Quadtree {
public:
    explicit Quadtree(Bounds<double> frame = kSAFrame) noexcept;
    ~Quadtree() noexcept;

    Quadtree(const Quadtree&)            = delete;
    Quadtree& operator=(const Quadtree&) = delete;

    bool insert(Bounds<double> bounds, std::uint32_t id) noexcept;

    void query(Bounds<double> range, std::vector<std::uint32_t>& out) const;

    std::size_t size()  const noexcept { return size_; }
    bool        empty() const noexcept { return size_ == 0; }
    void        clear() noexcept;

private:
    struct Entry {
        Bounds<double> bounds;
        std::uint32_t  id;
    };

    struct Node {
        Bounds<double>        frame;
        std::array<Node*, 4>  children{};   // NW, NE, SW, SE
        std::vector<Entry>    entries;
        bool                  isLeaf = true;
        std::uint32_t         depth  = 0;
    };

    void   clearNode(Node* n) noexcept;
    bool   insertInto(Node* n, const Entry& e) noexcept;
    void   subdivide(Node* n) noexcept;
    void   queryNode(const Node* n, const Bounds<double>& range,
                     std::vector<std::uint32_t>& out) const;

    Node*       root_ = nullptr;
    std::size_t size_ = 0;
};

} // namespace aviation::geometry
```

- [ ] **Step 2: Write `Quadtree.cpp`**

```cpp
// Quadtree.cpp — implementation (M3 / Step 3)
//
// Satisfies: O-FR-03
//
// Subdivision at depth k creates four children whose frames are the
// quadrant halves of the parent frame. Insertion is recursive: a
// non-leaf node forwards the entry to whichever child contains its
// AABB; if no child contains it fully, the entry stays at the current
// node. This keeps the index compact and queries fast.

#include "geometry/Quadtree.hpp"

#include <algorithm>

namespace aviation::geometry {

Quadtree::Quadtree(Bounds<double> frame) noexcept {
    root_       = new Node();
    root_->frame = frame;
    root_->isLeaf = true;
    root_->depth  = 0;
}

Quadtree::~Quadtree() noexcept { clear(); }

void Quadtree::clear() noexcept {
    clearNode(root_);
    root_ = nullptr;
    size_ = 0;
}

void Quadtree::clearNode(Node* n) noexcept {
    if (n == nullptr) return;
    for (Node* c : n->children) clearNode(c);
    delete n;
}

void Quadtree::subdivide(Node* n) noexcept {
    const double midLat = (n->frame.minLat + n->frame.maxLat) * 0.5;
    const double midLon = (n->frame.minLon + n->frame.maxLon) * 0.5;
    // NW: high lat, low lon
    n->children[0] = new Node();
    n->children[0]->frame = {midLat, n->frame.maxLat, n->frame.minLon, midLon};
    // NE: high lat, high lon
    n->children[1] = new Node();
    n->children[1]->frame = {midLat, n->frame.maxLat, midLon, n->frame.maxLon};
    // SW: low lat, low lon
    n->children[2] = new Node();
    n->children[2]->frame = {n->frame.minLat, midLat, n->frame.minLon, midLon};
    // SE: low lat, high lon
    n->children[3] = new Node();
    n->children[3]->frame = {n->frame.minLat, midLat, midLon, n->frame.maxLon};
    for (Node* c : n->children) {
        c->isLeaf = true;
        c->depth  = n->depth + 1;
    }
    n->isLeaf = false;

    // Re-home existing entries.
    std::vector<Entry> keep;
    keep.reserve(n->entries.size());
    for (const Entry& e : n->entries) {
        bool placed = false;
        for (Node* c : n->children) {
            if (c->frame.contains(e.bounds)) {
                c->entries.push_back(e);
                placed = true;
                break;
            }
        }
        if (!placed) keep.push_back(e);
    }
    n->entries = std::move(keep);
}

bool Quadtree::insertInto(Node* n, const Entry& e) noexcept {
    if (n == nullptr) return false;
    if (n->isLeaf) {
        if (n->entries.size() < kLeafCapacity || n->depth >= kMaxDepth) {
            n->entries.push_back(e);
            return true;
        }
        subdivide(n);
        // fall through to attempt insertion into a child
    }
    for (Node* c : n->children) {
        if (c->frame.contains(e.bounds)) {
            return insertInto(c, e);
        }
    }
    // Doesn't fit any quadrant; keep at this level.
    n->entries.push_back(e);
    return true;
}

bool Quadtree::insert(Bounds<double> bounds, std::uint32_t id) noexcept {
    if (root_ == nullptr || !root_->frame.intersects(bounds)) return false;
    const Entry e{bounds, id};
    const bool ok = insertInto(root_, e);
    if (ok) ++size_;
    return ok;
}

void Quadtree::queryNode(const Node* n, const Bounds<double>& range,
                         std::vector<std::uint32_t>& out) const {
    if (n == nullptr || !n->frame.intersects(range)) return;
    for (const Entry& e : n->entries) {
        if (e.bounds.intersects(range)) out.push_back(e.id);
    }
    for (Node* c : n->children) queryNode(c, range, out);
}

void Quadtree::query(Bounds<double> range, std::vector<std::uint32_t>& out) const {
    out.clear();
    if (root_ != nullptr) queryNode(root_, range, out);
}

} // namespace aviation::geometry
```

- [ ] **Step 3: Verify build**

```bash
cd /c/Development/OpenFlightP
./gradlew :app:clean assembleDebug 2>&1 | tail -8
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 4: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/geometry/Quadtree.hpp app/src/main/cpp/geometry/Quadtree.cpp
git commit -m "feat(geometry): Quadtree spatial index bounded to SA frame"
```

---

## Task 5: JNI surface — `nativeLoadOpenAir`, `nativeLoadObstacles`, count + query

**Files:**
- Modify: `app/src/main/cpp/native-lib.cpp`
- Modify: `app/src/main/java/com/openflightp/MainActivity.java`

- [ ] **Step 1: Extend `native-lib.cpp`**

Add includes at the top (after the existing storage includes):

```cpp
#include "geometry/Quadtree.hpp"
#include "parser/AirspaceTypes.hpp"
#include "parser/ObstacleParser.hpp"
#include "parser/ObstacleTypes.hpp"
#include "parser/OpenAirParser.hpp"
```

Add this anonymous-namespace state right after the existing globals:

```cpp
std::vector<aviation::parser::Airspace> g_airspaces;
aviation::geometry::Quadtree            g_obstacleTree;
```

Add the JNI methods inside the `extern "C"` block, right after the existing M2 methods:

```cpp
// Load an OpenAir file from disk. Returns the number of airspaces parsed
// (0 on failure).
JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeLoadOpenAir(JNIEnv* env, jclass, jstring path) {
    if (path == nullptr) return 0;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return 0;
    g_airspaces = aviation::parser::OpenAirParser::parseFile(cpath);
    env->ReleaseStringUTFChars(path, cpath);
    return static_cast<jint>(g_airspaces.size());
}

JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeCountAirspaces(JNIEnv*, jclass) {
    return static_cast<jint>(g_airspaces.size());
}

// Load the SACAA obstacle CSV and build the Quadtree.
JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeLoadObstacles(JNIEnv* env, jclass, jstring path) {
    if (path == nullptr) return 0;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return 0;
    const auto obstacles = aviation::parser::ObstacleParser::parseFile(cpath);
    env->ReleaseStringUTFChars(path, cpath);

    g_obstacleTree.clear();
    // Bounded loop (DO-178C §3.2). The parser already capped at
    // kMaxObstacles; we further cap at the tree's frame capacity.
    std::uint32_t id = 0;
    for (const auto& ob : obstacles) {
        if (id >= aviation::geometry::kMaxDepth * 4096u) break;
        // Build a tiny AABB around the point (1 km ≈ 0.009° lat, 0.011° lon).
        const double padLat = 0.0005;
        const double padLon = 0.0005;
        const aviation::geometry::Bounds<double> b{
                ob.latDD - padLat, ob.latDD + padLat,
                ob.lonDD - padLon, ob.lonDD + padLon
        };
        if (!g_obstacleTree.insert(b, id)) continue;
        ++id;
    }
    return static_cast<jint>(g_obstacleTree.size());
}

JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeCountObstacles(JNIEnv*, jclass) {
    return static_cast<jint>(g_obstacleTree.size());
}

// Query obstacles within `radiusKm` of (lat, lon). Returns a Java
// int[] of ids. Empty array on no results.
JNIEXPORT jintArray JNICALL
Java_com_openflightp_MainActivity_nativeQueryObstacles(JNIEnv* env, jclass,
                                                       jdouble lat, jdouble lon,
                                                       jdouble radiusKm) {
    // Rough degree conversion: 1° lat ≈ 111 km; 1° lon varies with cos(lat).
    const double cosLat = std::cos(lat * 3.14159265358979323846 / 180.0);
    const double dLat = radiusKm / 111.0;
    const double dLon = (cosLat > 1e-6) ? (radiusKm / (111.0 * cosLat)) : 1.0;
    const aviation::geometry::Bounds<double> range{
            lat - dLat, lat + dLat,
            lon - dLon, lon + dLon
    };
    std::vector<std::uint32_t> hits;
    g_obstacleTree.query(range, hits);

    jintArray arr = env->NewIntArray(static_cast<jsize>(hits.size()));
    if (arr == nullptr) return nullptr;
    if (!hits.empty()) {
        std::vector<jint> asJint(hits.size());
        for (std::size_t i = 0; i < hits.size(); ++i) asJint[i] = static_cast<jint>(hits[i]);
        env->SetIntArrayRegion(arr, 0, static_cast<jsize>(hits.size()), asJint.data());
    }
    return arr;
}
```

Also add `#include <cmath>` and `#include <vector>` at the top.

- [ ] **Step 2: Extend `MainActivity.java`**

Add these declarations to `MainActivity.java` (alongside the existing natives):

```java
    /** M3: parse an OpenAir airspace file. Returns airspaces parsed. */
    public static native int nativeLoadOpenAir(String path);

    /** M3: parsed-airspace count. */
    public static native int nativeCountAirspaces();

    /** M3: parse the SACAA obstacle CSV and build the Quadtree. */
    public static native int nativeLoadObstacles(String path);

    /** M3: obstacle count after parsing. */
    public static native int nativeCountObstacles();

    /** M3: query obstacles within radiusKm of (lat, lon). */
    public static native int[] nativeQueryObstacles(double lat, double lon, double radiusKm);
```

Append to `onCreate` (after the existing storage wiring):

```java
        // M3 wiring — optional data files. The OpenAir + obstacle files
        // are not bundled in the APK so these calls will return 0 in
        // a stock install; the methods exist so a future file-import
        // flow can populate the engine without a rebuild.
        File openAir  = new File(getFilesDir(), "openair.txt");
        File obstacles = new File(getFilesDir(), "obstacles.csv");
        int airspaceCount  = nativeLoadOpenAir(openAir.getAbsolutePath());
        int obstacleCount  = nativeLoadObstacles(obstacles.getAbsolutePath());
        tv.append("  air=" + airspaceCount + " obs=" + obstacleCount);
```

- [ ] **Step 3: Verify build**

```bash
cd /c/Development/OpenFlightP
./gradlew :app:clean assembleDebug 2>&1 | tail -8
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 4: Confirm new JNI symbols are exported**

```bash
NDK_BIN="/c/Users/corru/AppData/Local/Android/Sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/windows-x86_64/bin"
"$NDK_BIN/llvm-nm.exe" -D "/c/Development/OpenFlightP/app/build/intermediates/cxx/Debug/4c5h2w5p/obj/x86_64/libaviation_engine.so" 2>/dev/null | grep "Java_com_openflightp" | sort
```

Expected: 11 JNI symbols (6 from Step 2 + 5 from Step 3).

- [ ] **Step 5: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/native-lib.cpp app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(jni): expose OpenAir and obstacle parsers + spatial query"
```

---

## Task 6: Final integration verification

**Files:** none (verification only).

- [ ] **Step 1: Clean rebuild**

```bash
cd /c/Development/OpenFlightP
./gradlew :app:clean assembleDebug 2>&1 | tail -5
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 2: Verify both ABIs have all 11 JNI methods**

```bash
NDK_BIN="/c/Users/corru/AppData/Local/Android/Sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/windows-x86_64/bin"
for abi in arm64-v8a x86_64; do
  echo "=== $abi ==="
  "$NDK_BIN/llvm-nm.exe" -D "/c/Development/OpenFlightP/app/build/intermediates/cxx/Debug/4c5h2w5p/obj/$abi/libaviation_engine.so" 2>/dev/null \
    | grep "Java_com_openflightp" | wc -l
done
```

Expected: 11 in each ABI.

- [ ] **Step 3: Verify APK contains both .so files**

```bash
unzip -l "/c/Development/OpenFlightP/app/build/outputs/apk/debug/app-debug.apk" | grep aviation_engine
```

Expected: 2 entries (one per ABI).

- [ ] **Step 4: Commit anything pending**

```bash
cd /c/Development/OpenFlightP
git status
# If clean: nothing to do.
# If dirty: git add -A && git commit -m "chore: M3 verification cleanup"
```

---

## Self-Review Notes

- **Spec coverage:** V-FR-02 parser performance (Task 2 token-isolated coords), structurally typed models (Task 1), DO-178C §3.2 bounded loops (every parser has hard caps). O-FR-03 CSV ingestion (Task 3), Quadtree spatial partitioning with O(log N) bounding-box queries (Task 4 + Step 5 nativeQueryObstacles).
- **Type consistency:** `Vec2{lat, lon}` (OpenAir) and `Bounds<double>{minLat,maxLat,minLon,maxLon}` (Quadtree) — different shapes; Task 5 converts Vec2 → Bounds with a tiny padding AABB. No type drift.
- **JNI boundary:** `nativeQueryObstacles` returns `jintArray` (truncating uint32 → int32; tree IDs are sequential and well under 2³¹). No mismatch.
- **What is intentionally deferred:** obstacle proximity-alert loop (O-FR-03 sub-requirement "Compute distances every 250 ms") belongs to the render loop integration in Step 4 / M5. The Quadtree is the data structure; the per-tick proximity computation is the consumer. Step 3 ships the data + spatial index; Step 4 wires up the earcut triangulation that consumes airspace polygons.
- **Build flags:** none added. The parsers and Quadtree are pure standard library; no link changes needed.
- **Determinism:** Quadtree's quadrant order (NW, NE, SW, SE) is fixed; insertion order is the order of the source CSV. The same input always yields the same tree shape.