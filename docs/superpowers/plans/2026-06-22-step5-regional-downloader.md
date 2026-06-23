# Step 5: Regional MBTiles Downloader Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a regional MBTiles bulk downloader to the aviation engine: given a bounding box and a target `.mbtiles` file, compute the intersecting tile coordinate set across zoom levels 5–11, fetch each tile via the existing `NetworkFetcher` (Java `HttpClient`), and write the bytes into a freshly-created MBTiles container using standard TMS-flipped `tile_row` semantics. Expose a JNI surface `nativeDownloadRegion(...)` that runs the batch and returns the number of tiles written.

**Architecture:** Three new pieces — (1) a pure `Mercator` helper in `geometry/WebMercator.{hpp,cpp}` for `lat/lon ↔ tile (z,x,y)` math (the existing `Quadtree` already references Web Mercator in `build_plan.md` §1 but it was deferred; this plan finally lands it); (2) a `RegionalDownloader` class in `storage/RegionalDownloader.{hpp,cpp}` that composes `NetworkFetcher` + a write-side MBTiles writer (built on the existing `SqliteDb` / `SqliteStmt`); (3) one new JNI method on `native-lib.cpp` and a matching Java declaration in `MainActivity.java`. Tile URL is a runtime-configurable template string (default OpenStreetMap standard tile pattern); the user can override it at JNI call time.

**Tech Stack:** C++20, SQLite3 amalgamation (already vendored), existing Android NDK r27, Java 17 HttpURLConnection via `HttpClient.java` (no new dependencies).

## Global Constraints

- C++20 with `-fno-exceptions -fno-rtti` (build_plan.md §2).
- Target ABIs are `arm64-v8a` and `x86_64` only (requirements_spec.md §2).
- Every iterative loop handling external data has a hard-coded upper bound (requirements_spec.md §3.2).
- Every source file header carries a `// Satisfies:` traceability tag (requirements_spec.md §3.2).
- JNI method names follow the pattern `Java_com_openflightp_MainActivity_nativeXxx`.
- H-FR-01: zoom levels 5 through 11 inclusive (exact range; do not extrapolate).
- H-FR-01: bounding box expressed as `(minLat, minLon, maxLat, maxLon)` in WGS84 decimal degrees, South-positive latitude / East-positive longitude (matches the existing `parser::Airspace::Vec2` convention).
- Pre-existing infra (`SqliteDb`, `SqliteStmt`, `NetworkFetcher`, `HttpClient.java`) must be reused unchanged — do not duplicate or fork.
- MBTiles spec: `tile_row` is **TMS-flipped** relative to Slippy Map Y; the writer must convert.

---

## Task 1: Add `geometry/WebMercator.{hpp,cpp}`

**Files:**
- Create: `app/src/main/cpp/geometry/WebMercator.hpp`
- Create: `app/src/main/cpp/geometry/WebMercator.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt` (add the new file to `HOST_SOURCES`).

**Interfaces:**
- Consumes: nothing.
- Produces: `Mercator::deg2num(lat, lon, z) -> (x, y)` (Slippy Map Y) and `Mercator::num2deg(x, y, z) -> (lat, lon)`. Both operate in `double` precision. `deg2num` clamps to `[0, 2^z - 1]` for safety against out-of-bounds bounding boxes. The slippy Y is in `[0, 2^z - 1]`.

- [ ] **Step 1: Write `WebMercator.hpp`**

```cpp
// WebMercator.hpp — Slippy Map (XYZ) tile-coord helpers (M2 / Step 5)
//
// Satisfies: H-FR-01 ("The system must accept a geographical bounding
//            box, calculate intersecting tile coordinates for zoom
//            levels 5 through 11").
//
// All inputs are WGS84 decimal degrees with the project convention
// (South-positive latitude, East-positive longitude). Conversion to
// Web Mercator uses EPSG:3857 formulas; the result is integer tile
// coordinates (x, y) in the standard XYZ / Slippy Map space where
//   x ∈ [0, 2^z - 1]
//   y ∈ [0, 2^z - 1]
// with y = 0 at the top (north). MBTiles tile_row storage flips this.

#pragma once

#include <cstdint>
#include <utility>

namespace aviation::geometry {

class Mercator {
public:
    Mercator() = delete;

    // Convert WGS84 (lat, lon) in degrees to Slippy Map tile coordinates
    // at integer zoom level `z`. Output (x, y) is clamped to the valid
    // tile range [0, 2^z - 1] so out-of-frame inputs do not produce
    // negative or out-of-range coordinates.
    static std::pair<std::uint32_t, std::uint32_t>
    deg2num(double latDeg, double lonDeg, int z) noexcept;

    // Inverse of deg2num — returns the (lat, lon) of the **north-west**
    // corner of the tile at (x, y, z). Used to verify a bounding box
    // maps to the expected tiles without doing actual tile math.
    static std::pair<double, double>
    num2deg(std::uint32_t x, std::uint32_t y, int z) noexcept;

    // Tile-coordinate count along one axis at zoom z: 2^z, clamped to
    // a safe ceiling so callers can use it as a loop bound.
    static std::uint32_t axisExtent(int z) noexcept;
};

} // namespace aviation::geometry
```

- [ ] **Step 2: Write `WebMercator.cpp`**

```cpp
// WebMercator.cpp — implementation (M2 / Step 5)
//
// Satisfies: H-FR-01

#include "geometry/WebMercator.hpp"

#include <algorithm>
#include <cmath>

namespace aviation::geometry {

namespace {

constexpr double kPi = 3.14159265358979323846;

// 2^z, capped at a safe ceiling so degenerate zoom values can't blow
// the address space. Zoom 30 already covers the whole planet 1 billion
// times over; we never approach that in practice.
std::uint32_t pow2Clamped(int z) noexcept {
    if (z <= 0) return 1;
    if (z >= 30) return 1u << 30;
    return static_cast<std::uint32_t>(1) << z;
}

} // namespace

std::uint32_t Mercator::axisExtent(int z) noexcept {
    return pow2Clamped(z);
}

std::pair<std::uint32_t, std::uint32_t>
Mercator::deg2num(double latDeg, double lonDeg, int z) noexcept {
    if (z < 0) z = 0;
    if (z > 30) z = 30;
    const std::uint32_t n = pow2Clamped(z);

    // Clamp latitude to the Web Mercator valid range to avoid NaN.
    // Mercator asymptotes at +/- 85.05113° (the Web Mercator limit).
    if (latDeg >  85.05113) latDeg =  85.05113;
    if (latDeg < -85.05113) latDeg = -85.05113;

    const double latRad = latDeg * kPi / 180.0;
    const double lonRad = lonDeg * kPi / 180.0;

    const double xf = (lonRad + kPi) / (2.0 * kPi);
    double xt = xf * static_cast<double>(n);

    const double sinLat = std::sin(latRad);
    // Numerically safe: log(tan(pi/4 + lat/2)) is undefined exactly
    // at the poles; clamp the argument to keep it finite.
    double yf = 1.0 - std::log(std::tan(kPi / 4.0 + latRad / 2.0)
                              + 1.0 / std::cos(latRad)) / kPi;
    // Fallback when the closed-form blows up near the poles.
    if (!(yf >= 0.0 && yf <= 1.0)) {
        yf = 0.5 - std::log(
            (1.0 + sinLat) / (1.0 - sinLat)
        ) / (4.0 * kPi);
    }
    double yt = yf * static_cast<double>(n);

    auto clamp = [n](double v) -> std::uint32_t {
        if (v < 0.0) return 0;
        if (v >= static_cast<double>(n)) return n - 1;
        return static_cast<std::uint32_t>(v);
    };
    return {clamp(xt), clamp(yt)};
}

std::pair<double, double>
Mercator::num2deg(std::uint32_t x, std::uint32_t y, int z) noexcept {
    if (z < 0) z = 0;
    if (z > 30) z = 30;
    const std::uint32_t n = pow2Clamped(z);
    if (x >= n) x = n - 1;
    if (y >= n) y = n - 1;

    const double lonDeg = static_cast<double>(x) / static_cast<double>(n) * 360.0 - 180.0;
    const double yf = kPi * (1.0 - 2.0 * static_cast<double>(y) / static_cast<double>(n));
    const double latDeg = std::atan(std::sinh(yf)) * 180.0 / kPi;
    return {latDeg, lonDeg};
}

} // namespace aviation::geometry
```

- [ ] **Step 3: Update the host test `CMakeLists.txt` to compile the new file**

Edit `app/src/test/cpp/CMakeLists.txt`, replace the `HOST_SOURCES` list with:

```cmake
set(HOST_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/Tessellator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/WebMercator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/OpenAirParser.cpp"
)
```

- [ ] **Step 4: Write a host test for `WebMercator`**

Create `app/src/test/cpp/webmercator_test.cpp`:

```cpp
// webmercator_test.cpp — host-side verification of aviation::geometry::Mercator.
//
// Reference values come from the canonical Slippy Map test cases; see
// https://wiki.openstreetmap.org/wiki/Slippy_map_tilenames for the
// example (lat=0, lon=0) at z=2 → (2, 2).

#include <cmath>
#include <cstdio>
#include <utility>

#include "geometry/WebMercator.hpp"

using aviation::geometry::Mercator;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)
}

int main() {
    // (0, 0) at z=2 → (2, 2) — the canonical reference.
    {
        const auto p = Mercator::deg2num(0.0, 0.0, 2);
        CHECK(p.first == 2, "(0,0) z=2 -> x=2");
        CHECK(p.second == 2, "(0,0) z=2 -> y=2");
    }
    // axisExtent grows as 2^z.
    CHECK(Mercator::axisExtent(0) == 1,  "axisExtent(0)=1");
    CHECK(Mercator::axisExtent(5) == 32, "axisExtent(5)=32");
    CHECK(Mercator::axisExtent(11) == 2048, "axisExtent(11)=2048");

    // South Africa bounding box (full SA frame) at z=5 lands on a
    // small handful of tiles (>= 1, <= 16 — sanity bound).
    {
        const auto nw = Mercator::deg2num(-22.0, 16.0, 5);
        const auto se = Mercator::deg2num(-35.0, 33.0, 5);
        const auto dx = (se.first  >= nw.first)  ? (se.first  - nw.first)  : 0u;
        const auto dy = (nw.second >= se.second) ? (nw.second - se.second) : 0u;
        const auto nTiles = (dx + 1u) * (dy + 1u);
        CHECK(nTiles >= 1 && nTiles <= 16, "SA z=5 yields 1..16 tiles");
    }

    // num2deg(deg2num(...)) round-trip is within ~1e-6 degrees.
    {
        const double lat = -26.1392;  // Johannesburg-ish
        const double lon =  28.2460;
        const auto p = Mercator::deg2num(lat, lon, 11);
        const auto back = Mercator::num2deg(p.first, p.second, 11);
        const double dLat = std::fabs(back.first - lat);
        const double dLon = std::fabs(back.second - lon);
        CHECK(dLat < 1e-3, "lat round-trip < 1e-3 deg");
        CHECK(dLon < 1e-3, "lon round-trip < 1e-3 deg");
    }

    // Clamp: out-of-frame inputs return [0, 2^z-1] bounds.
    {
        const auto p = Mercator::deg2num(200.0, -500.0, 11);
        CHECK(p.first  == 0, "out-of-frame lon clamps to x=0");
        CHECK(p.second == 2047, "out-of-frame lat clamps to y=2047");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "webmercator_test: all checks passed\n");
    return 0;
}
```

Add a test entry to `app/src/test/cpp/CMakeLists.txt`:

```cmake
add_executable(webmercator_test webmercator_test.cpp)
target_link_libraries(webmercator_test PRIVATE aviation_host)
add_test(NAME webmercator_test COMMAND webmercator_test)
```

- [ ] **Step 5: Build & run host tests**

Run (PowerShell, with the MinGW PATH already documented in memory):
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
Push-Location "C:\Development\OpenFlightP\app\src\test\cpp"
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ 2>&1 | Select-Object -Last 5
cmake --build build 2>&1 | Select-Object -Last 10
ctest --test-dir build --output-on-failure
Pop-Location
```
Expected: `100% tests passed, 0 tests failed out of 3`.

- [ ] **Step 6: NDK build**

Run (PowerShell):
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 7: Commit**

```bash
git add app/src/main/cpp/geometry/WebMercator.hpp app/src/main/cpp/geometry/WebMercator.cpp app/src/test/cpp/CMakeLists.txt app/src/test/cpp/webmercator_test.cpp
git commit -m "feat(geometry): WebMercator helpers for Slippy Map tile coords (Step 5)"
```

---

## Task 2: Add `storage/RegionalDownloader.{hpp,cpp}`

**Files:**
- Create: `app/src/main/cpp/storage/RegionalDownloader.hpp`
- Create: `app/src/main/cpp/storage/RegionalDownloader.cpp`

**Interfaces:**
- Consumes: `NetworkFetcher&` (existing), bounding box `(minLat, maxLat, minLon, maxLon)` with the project convention (lat is South-positive, lon is East-positive), zoom range `[zMin, zMax]` (default 5..11), tile URL template string using `{s}/{z}/{x}/{y}` placeholders (default OpenStreetMap standard), target `.mbtiles` output path.
- Produces: an `MbtilesWriter` (private inner class) that owns a `SqliteDb` opened in read-write mode and prepares the standard MBTiles `tiles` + `metadata` schema. The downloader enumerates `(z, x, y)` tuples, fetches via the `NetworkFetcher`, and writes each successful response as a row.
- Return value: `int` count of tiles successfully written. Negative on setup failure.

- [ ] **Step 1: Write `RegionalDownloader.hpp`**

```cpp
// RegionalDownloader.hpp — Bounding-box → MBTiles batch downloader (M2 / Step 5)
//
// Satisfies: H-FR-01 ("Regional Downloader: The system must accept a
//            geographical bounding box, calculate intersecting tile
//            coordinates for zoom levels 5 through 11, and batch
//            download them into a target local .mbtiles container.")

#pragma once

#include <cstdint>
#include <string>

namespace aviation::storage {

class NetworkFetcher;     // fwd
class SqliteDb;           // fwd
class SqliteStmt;         // fwd

class RegionalDownloader {
public:
    RegionalDownloader() noexcept;
    ~RegionalDownloader() noexcept;

    RegionalDownloader(const RegionalDownloader&)            = delete;
    RegionalDownloader& operator=(const RegionalDownloader&) = delete;

    // The default tile URL template. Subdomains ({s}) are a, b, c.
    static const char* kDefaultTileUrlTemplate;

    // Hard upper bound on the number of tiles any single batch can
    // touch (DO-178C §3.2). At z=11 the SA frame ~ 2500 tiles; 16384
    // is the next power of two above that with headroom.
    static constexpr std::uint32_t kMaxTilesPerBatch = 16'384;

    // Setter for the URL template. Pass an empty string to revert to
    // the default.
    void setTileUrlTemplate(const std::string& tmpl) noexcept;

    // Download every tile in `[zMin, zMax]` that intersects the bounding
    // box and write the response bytes to `outputPath` (a fresh MBTiles
    // container — any existing file at that path is overwritten).
    // Returns the number of tiles successfully written, or a negative
    // value on setup failure (-1: file open, -2: schema, -3: fetcher
    // not attached).
    //
    // `fetcher` must outlive this call; the downloader holds a pointer
    // but does not take ownership.
    int download(NetworkFetcher& fetcher,
                 double minLatDeg, double maxLatDeg,
                 double minLonDeg, double maxLonDeg,
                 int    zMin, int    zMax,
                 const std::string& outputPath) noexcept;

private:
    std::string tileUrlTemplate_;

    // Inner write-side helper.
    class MbtilesWriter;
    MbtilesWriter* writer_ = nullptr;
};

} // namespace aviation::storage
```

- [ ] **Step 2: Write `RegionalDownloader.cpp`**

```cpp
// RegionalDownloader.cpp — implementation (M2 / Step 5)
//
// Satisfies: H-FR-01

#include "storage/RegionalDownloader.hpp"

#include "geometry/WebMercator.hpp"
#include "storage/NetworkFetcher.hpp"
#include "storage/SqliteDb.hpp"
#include "storage/TileTypes.hpp"

#include <android/log.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace aviation::storage {

namespace {

constexpr const char* kLogTag = "AviationRegDl";

// Standard MBTiles schema — see https://github.com/mapbox/mbtiles-spec
// for the exact DDL. tile_data is the raw tile image bytes; tile_row
// is TMS-flipped relative to Slippy Map Y (see MBTilesWriter::write()).
constexpr const char* kCreateTilesSql =
    "CREATE TABLE IF NOT EXISTS tiles ("
    "  zoom_level  INTEGER NOT NULL,"
    "  tile_column INTEGER NOT NULL,"
    "  tile_row    INTEGER NOT NULL,"
    "  tile_data   BLOB    NOT NULL,"
    "  PRIMARY KEY (zoom_level, tile_column, tile_row)"
    ");";

constexpr const char* kCreateMetadataSql =
    "CREATE TABLE IF NOT EXISTS metadata ("
    "  name  TEXT NOT NULL PRIMARY KEY,"
    "  value TEXT NOT NULL"
    ");";

constexpr const char* kInsertTileSql =
    "INSERT OR REPLACE INTO tiles "
    "(zoom_level, tile_column, tile_row, tile_data) VALUES (?, ?, ?, ?);";

constexpr const char* kInsertMetaSql =
    "INSERT OR REPLACE INTO metadata (name, value) VALUES (?, ?);";

} // namespace

const char* RegionalDownloader::kDefaultTileUrlTemplate =
    "https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png";

// Inner class — full definition here so the header stays sqlite-free.
class RegionalDownloader::MbtilesWriter {
public:
    MbtilesWriter() noexcept = default;
    ~MbtilesWriter() noexcept { close(); }

    MbtilesWriter(const MbtilesWriter&)            = delete;
    MbtilesWriter& operator=(const MbtilesWriter&) = delete;

    bool open(const std::string& path) noexcept {
        close();
        db_ = new SqliteDb();
        // Open read-write; SqliteDb will create the file if missing.
        if (!db_->openReadWrite(path)) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "openReadWrite(%s) failed: %s",
                                path.c_str(), db_->lastError());
            close();
            return false;
        }
        if (!stmt_.prepare(*db_, kInsertTileSql)) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "prepare INSERT failed: %s",
                                stmt_.lastError());
            close();
            return false;
        }
        // Create the schema (idempotent if a previous partial file exists).
        char* errmsg = nullptr;
        if (sqlite3_exec(db_->raw(), kCreateTilesSql, nullptr, nullptr, &errmsg) != SQLITE_OK) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "CREATE tiles failed: %s", errmsg);
            sqlite3_free(errmsg);
            close();
            return false;
        }
        if (sqlite3_exec(db_->raw(), kCreateMetadataSql, nullptr, nullptr, &errmsg) != SQLITE_OK) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "CREATE metadata failed: %s", errmsg);
            sqlite3_free(errmsg);
            close();
            return false;
        }
        writeMeta("name",    "openflightp-regional");
        writeMeta("format",  "png");
        writeMeta("minzoom", "5");
        writeMeta("maxzoom", "11");
        writeMeta("type",    "overlay");
        return true;
    }

    bool write(int z, std::uint32_t x, std::uint32_t slippyY,
               const std::uint8_t* data, std::size_t bytes) noexcept {
        if (db_ == nullptr || !stmt_.isPrepared()) return false;
        if (data == nullptr || bytes == 0) return false;
        // MBTiles tile_row is TMS-flipped: stored = (2^z - 1) - slippyY.
        const std::uint64_t tmsRow =
            (static_cast<std::uint64_t>(1) << z) - 1ULL
            - static_cast<std::uint64_t>(slippyY);
        stmt_.bindInt(1, z);
        stmt_.bindInt(2, static_cast<std::int64_t>(x));
        stmt_.bindInt(3, static_cast<std::int64_t>(tmsRow));
        stmt_.bindBlob(4, data, bytes);
        const bool ok = stmt_.step();
        stmt_.reset();
        return ok; // step() returns true on ROW for INSERT, which is fine.
    }

    void close() noexcept {
        stmt_.finalize();
        if (db_ != nullptr) { delete db_; db_ = nullptr; }
    }

private:
    void writeMeta(const char* name, const char* value) noexcept {
        SqliteStmt meta;
        if (!meta.prepare(*db_, kInsertMetaSql)) return;
        meta.bindText(1, name, std::strlen(name));
        meta.bindText(2, value, std::strlen(value));
        meta.step();
        meta.reset();
    }

    SqliteDb*   db_   = nullptr;
    SqliteStmt  stmt_;
};

RegionalDownloader::RegionalDownloader() noexcept
    : tileUrlTemplate_(kDefaultTileUrlTemplate) {}

RegionalDownloader::~RegionalDownloader() noexcept {
    if (writer_ != nullptr) { delete writer_; writer_ = nullptr; }
}

void RegionalDownloader::setTileUrlTemplate(const std::string& tmpl) noexcept {
    tileUrlTemplate_ = tmpl.empty() ? std::string(kDefaultTileUrlTemplate) : tmpl;
}

// Replace {s} / {z} / {x} / {y} placeholders. The {s} placeholder
// rotates through "a", "b", "c" deterministically per tile so adjacent
// requests don't always hit the same subdomain.
static std::string buildUrl(const std::string& tmpl,
                            int z, std::uint32_t x, std::uint32_t y,
                            std::uint32_t counter) noexcept {
    std::string out;
    out.reserve(tmpl.size() + 8);
    for (std::size_t i = 0; i < tmpl.size(); ++i) {
        const char c = tmpl[i];
        if (c == '{' && i + 2 < tmpl.size()) {
            if (tmpl[i + 1] == 's' && tmpl[i + 2] == '}') {
                const char sub = static_cast<char>('a' + (counter % 3));
                out.push_back(sub);
                i += 2; continue;
            }
            if (tmpl[i + 1] == 'z' && tmpl[i + 2] == '}') {
                out.append(std::to_string(z));
                i += 2; continue;
            }
            if (tmpl[i + 1] == 'x' && tmpl[i + 2] == '}') {
                out.append(std::to_string(x));
                i += 2; continue;
            }
            if (tmpl[i + 1] == 'y' && tmpl[i + 2] == '}') {
                out.append(std::to_string(y));
                i += 2; continue;
            }
        }
        out.push_back(c);
    }
    return out;
}

int RegionalDownloader::download(NetworkFetcher& fetcher,
                                 double minLatDeg, double maxLatDeg,
                                 double minLonDeg, double maxLonDeg,
                                 int    zMin, int    zMax,
                                 const std::string& outputPath) noexcept {
    if (!fetcher.isAttached()) return -3;
    if (zMin < 0) zMin = 0;
    if (zMax > 30) zMax = 30;
    if (zMax < zMin) std::swap(zMin, zMax);

    if (writer_ != nullptr) { delete writer_; writer_ = nullptr; }
    writer_ = new MbtilesWriter();
    if (!writer_->open(outputPath)) {
        delete writer_; writer_ = nullptr;
        return -1;
    }

    int written = 0;
    std::uint32_t counter = 0;
    for (int z = zMin; z <= zMax; ++z) {
        // Compute the (x, y) range that intersects the bounding box.
        const auto nw = aviation::geometry::Mercator::deg2num(maxLatDeg, minLonDeg, z);
        const auto se = aviation::geometry::Mercator::deg2num(minLatDeg, maxLonDeg, z);
        const std::uint32_t xMin = std::min(nw.first,  se.first);
        const std::uint32_t xMax = std::max(nw.first,  se.first);
        const std::uint32_t yMin = std::min(nw.second, se.second);
        const std::uint32_t yMax = std::max(nw.second, se.second);
        const std::uint64_t xCount = static_cast<std::uint64_t>(xMax) - xMin + 1ULL;
        const std::uint64_t yCount = static_cast<std::uint64_t>(yMax) - yMin + 1ULL;
        const std::uint64_t total  = xCount * yCount;
        if (total > kMaxTilesPerBatch) {
            __android_log_print(ANDROID_LOG_WARN, kLogTag,
                "z=%d would write %llu tiles, exceeds cap %u; skipping",
                z, static_cast<unsigned long long>(total),
                static_cast<unsigned>(kMaxTilesPerBatch));
            continue;
        }
        for (std::uint64_t yi = 0; yi < yCount; ++yi) {
            const std::uint32_t y = yMin + static_cast<std::uint32_t>(yi);
            for (std::uint64_t xi = 0; xi < xCount; ++xi) {
                const std::uint32_t x = xMin + static_cast<std::uint32_t>(xi);
                const std::string url = buildUrl(tileUrlTemplate_, z, x, y, counter);
                const TileBlob b = fetcher.fetch(url);
                if (!b.bytes.empty()) {
                    if (writer_->write(z, x, y, b.bytes.data(), b.bytes.size())) {
                        ++written;
                    }
                }
                ++counter;
            }
        }
    }
    delete writer_; writer_ = nullptr;
    return written;
}

} // namespace aviation::storage
```

Note: the `.cpp` references `sqlite3_exec` / `sqlite3_free` and `SQLITE_OK` directly because `SqliteDb::openReadWrite` already opened the DB and we need to run schema DDL outside the prepared-statement path. The `sqlite3` header is reachable transitively through `SqliteDb.hpp` → `sqlite3.h`.

- [ ] **Step 3: NDK build**

Run (PowerShell):
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`. If anything is red, fix and re-run before continuing.

- [ ] **Step 4: Commit**

```bash
git add app/src/main/cpp/storage/RegionalDownloader.hpp app/src/main/cpp/storage/RegionalDownloader.cpp
git commit -m "feat(storage): RegionalDownloader — bbox to MBTiles batch writer"
```

---

## Task 3: Extend JNI surface with `nativeDownloadRegion`

**Files:**
- Modify: `app/src/main/cpp/native-lib.cpp` — add a new JNI method `nativeDownloadRegion(jdouble, jdouble, jdouble, jdouble, jint, jint, jstring)` that returns a `jint` count.
- Modify: `app/src/main/java/com/openflightp/MainActivity.java` — add the Java declaration and a smoke call in `onCreate`.

**Interfaces:**
- Consumes: `g_networkFetcher` (existing global, attached in `nativeSetHttpClient`) and the bounding box / zoom range arguments. The output `.mbtiles` path is interpreted as the absolute filesystem path passed in from Java (the caller is responsible for resolving the file location, e.g. `getFilesDir()`).
- Produces: number of tiles written (`>= 0`), or one of the negative error codes from `RegionalDownloader::download`.

- [ ] **Step 1: Add the JNI method**

In `app/src/main/cpp/native-lib.cpp`, add the include and method.

Add the include next to the other `storage/` includes:
```cpp
#include "storage/RegionalDownloader.hpp"
```

Insert immediately after the existing `nativeTriangulateAirspace` block:

```cpp
// ---------------------------------------------------------------------------
// M2 — Regional downloader surface (Step 5)
// ---------------------------------------------------------------------------

// Batch download every tile in [zMin, zMax] that intersects the
// bounding box (minLat, minLon, maxLat, maxLon) — note argument order
// matches the project convention of South-positive latitude — into
// a fresh MBTiles container at `outputPath`. Returns the number of
// tiles successfully written (>= 0), or a negative error code:
//   -1 — file / schema setup failed
//   -3 — HttpClient not attached (call nativeSetHttpClient first)
JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeDownloadRegion(
    JNIEnv* env, jclass,
    jdouble minLat, jdouble minLon,
    jdouble maxLat, jdouble maxLon,
    jint    zMin,   jint    zMax,
    jstring outputPath) {
    if (outputPath == nullptr) return -1;
    const char* cpath = env->GetStringUTFChars(outputPath, nullptr);
    if (cpath == nullptr) return -1;
    const std::string path(cpath);
    env->ReleaseStringUTFChars(outputPath, cpath);

    aviation::storage::RegionalDownloader dl;
    const int n = dl.download(g_networkFetcher,
                              static_cast<double>(minLat),
                              static_cast<double>(maxLat),
                              static_cast<double>(minLon),
                              static_cast<double>(maxLon),
                              static_cast<int>(zMin),
                              static_cast<int>(zMax),
                              path);
    return static_cast<jint>(n);
}
```

- [ ] **Step 2: Add the Java declaration + smoke call**

In `app/src/main/java/com/openflightp/MainActivity.java`, immediately after the existing `nativeTriangulateAirspace` declaration:

```java
/**
 * M2 / Step 5: batch-download every tile in [zMin, zMax] that intersects
 * the bounding box into a fresh .mbtiles container at outputPath.
 * Returns the number of tiles written, or a negative error code.
 * Convention: lat is South-positive (matches OpenAir parser).
 */
public static native int nativeDownloadRegion(
    double minLat, double minLon,
    double maxLat, double maxLon,
    int zMin, int zMax,
    String outputPath);
```

In `onCreate`, append at the very end (after the existing triangulation smoke line):

```java
// M2 / Step 5 smoke probe — request a tiny z=5..5 download around
// Johannesburg. With no internet the count will be 0; the call exercises
// the bounding-box math + schema setup end-to-end.
File regional = new File(getFilesDir(), "regional_smoke.mbtiles");
int dl = nativeDownloadRegion(-26.5, 27.5, -26.0, 28.5, 5, 5,
                              regional.getAbsolutePath());
tv.append("  dl=" + dl);
```

- [ ] **Step 3: NDK build and verify 13 JNI symbols**

Run (PowerShell):
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`.

Then:
```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $count = (& "$NDK\llvm-nm.exe" -D "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug\*\obj\$abi\libaviation_engine.so" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "$abi: $count"
}
& "$NDK\llvm-nm.exe" -D "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug\*\obj\arm64-v8a\libaviation_engine.so" 2>$null | Select-String "Java_com_openflightp" | Sort-Object
```
Expected: both ABIs print `13`. The new symbol is `Java_com_openflightp_MainActivity_nativeDownloadRegion`.

- [ ] **Step 4: Commit**

```bash
git add app/src/main/cpp/native-lib.cpp app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(jni): expose nativeDownloadRegion for batch MBTiles download"
```

---

## Task 4: Add host-side tests for the MBTiles writer schema + bounding-box math

**Files:**
- Create: `app/src/test/cpp/regional_downloader_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt` (add the new test).

**Interfaces:**
- Consumes: `aviation::geometry::Mercator` (Task 1), the standard MBTiles DDL.
- Produces: an executable `regional_downloader_test` that writes a fresh MBTiles file into a temp path and asserts the schema + tile_row flipping on it.

This test exercises the writer schema only — it does **not** make network calls (no `NetworkFetcher` dependency, no `HttpClient`). The `MbtilesWriter` inner class is private, so this test re-implements the same DDL inline against the public `SqliteDb` / `SqliteStmt` wrappers and verifies the invariant we depend on.

- [ ] **Step 1: Write `regional_downloader_test.cpp`**

```cpp
// regional_downloader_test.cpp — host-side verification of MBTiles schema
// and bounding-box → tile-coord intersection. This test does NOT exercise
// the network path — only the schema and tile-coord math. The JNI surface
// covers the full end-to-end call at the Android app layer.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "geometry/WebMercator.hpp"
#include "storage/SqliteDb.hpp"

using aviation::geometry::Mercator;
using aviation::storage::SqliteDb;
using aviation::storage::SqliteStmt;

namespace {

int g_failures = 0;

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

std::string tmpPath() {
    const char* tmp = std::getenv("TMPDIR");
    std::string base = (tmp != nullptr) ? tmp : "/tmp";
    base += "/regional_test_XXXXXX.mbtiles";
    if (std::mktemp(base.data()) == nullptr) {
        std::perror("mktemp");
        std::abort();
    }
    return base;
}

} // namespace

int main() {
    // (1) Bounding-box math: SA frame at z=5..7 is a few tiles per zoom.
    // The exact count depends on where the lat/lon edges land, but it
    // must be small and bounded.
    for (int z = 5; z <= 7; ++z) {
        const auto nw = Mercator::deg2num(-22.0, 16.0, z);
        const auto se = Mercator::deg2num(-35.0, 33.0, z);
        const auto xCount = (se.first  >= nw.first)  ? (se.first  - nw.first  + 1) : 0u;
        const auto yCount = (nw.second >= se.second) ? (nw.second - se.second + 1) : 0u;
        const auto nTiles = xCount * yCount;
        std::printf("z=%d xCount=%u yCount=%u nTiles=%u\n", z, xCount, yCount, nTiles);
        CHECK(nTiles > 0, "z in [5,7] yields > 0 tiles for SA frame");
        CHECK(nTiles <= 256u, "z in [5,7] yields <= 256 tiles for SA frame");
    }

    // (2) MBTiles schema round-trip — write one tile, read it back.
    const std::string path = tmpPath();
    {
        SqliteDb db;
        CHECK(db.openReadWrite(path), "openReadWrite new mbtiles");

        // Run schema DDL inline (same as RegionalDownloader::MbtilesWriter).
        const char* createTiles =
            "CREATE TABLE tiles ("
            "  zoom_level  INTEGER NOT NULL,"
            "  tile_column INTEGER NOT NULL,"
            "  tile_row    INTEGER NOT NULL,"
            "  tile_data   BLOB    NOT NULL,"
            "  PRIMARY KEY (zoom_level, tile_column, tile_row)"
            ");";
        const char* createMeta =
            "CREATE TABLE metadata (name TEXT NOT NULL PRIMARY KEY, value TEXT NOT NULL);";
        char* errmsg = nullptr;
        CHECK(sqlite3_exec(db.raw(), createTiles, nullptr, nullptr, &errmsg) == SQLITE_OK,
              "CREATE tiles");
        CHECK(sqlite3_exec(db.raw(), createMeta,  nullptr, nullptr, &errmsg) == SQLITE_OK,
              "CREATE metadata");

        // Insert one tile at (z=5, x=18, slippy y=20) — TMS row = 31 - 20 = 11.
        const std::uint64_t tmsRow = (1ULL << 5) - 1ULL - 20ULL;
        SqliteStmt stmt;
        CHECK(stmt.prepare(db,
            "INSERT OR REPLACE INTO tiles "
            "(zoom_level, tile_column, tile_row, tile_data) VALUES (?, ?, ?, ?)"),
            "prepare INSERT");
        stmt.bindInt(1, 5);
        stmt.bindInt(2, 18);
        stmt.bindInt(3, static_cast<std::int64_t>(tmsRow));
        const std::uint8_t blob[6] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A};
        stmt.bindBlob(4, blob, sizeof(blob));
        stmt.step();
        stmt.reset();
    }

    // (3) Read it back and confirm the TMS-flipped row.
    {
        SqliteDb db;
        CHECK(db.openReadOnly(path), "reopen mbtiles RO");
        SqliteStmt stmt;
        CHECK(stmt.prepare(db,
            "SELECT zoom_level, tile_column, tile_row, length(tile_data) "
            "FROM tiles WHERE zoom_level = 5 AND tile_column = 18"),
            "prepare SELECT");
        CHECK(stmt.step(), "SELECT returns ROW");
        CHECK(stmt.columnInt64(0) == 5, "zoom_level=5");
        CHECK(stmt.columnInt64(1) == 18, "tile_column=18");
        CHECK(stmt.columnInt64(2) == 11, "tile_row=TMS-flipped=11");
        CHECK(stmt.columnInt64(3) == 6, "tile_data length=6 bytes");
    }

    // Best-effort cleanup.
    std::remove(path.c_str());

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "regional_downloader_test: all checks passed\n");
    return 0;
}
```

This test needs `<sqlite3.h>` and `<cstdlib>` (for `std::remove` / `mktemp`). The `sqlite3_exec` and `sqlite3_free` symbols come from the linked amalgamation.

- [ ] **Step 2: Wire it into the host CMake**

Edit `app/src/test/cpp/CMakeLists.txt`. Replace the source list:

```cmake
set(HOST_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/Tessellator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/WebMercator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/OpenAirParser.cpp"
)
```

And add at the bottom (after the existing test entries):

```cmake
# regional_downloader_test needs sqlite3 (for sqlite3_exec / sqlite3_free
# used inline to set up the schema). We link the vendored amalgamation
# directly — it's the same file the Android build compiles.
add_executable(regional_downloader_test regional_downloader_test.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party/sqlite/sqlite3.c")
target_include_directories(regional_downloader_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party/sqlite"
)
target_compile_definitions(regional_downloader_test PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
)
add_test(NAME regional_downloader_test COMMAND regional_downloader_test)
```

- [ ] **Step 3: Build & run host tests**

Run (PowerShell):
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
Push-Location "C:\Development\OpenFlightP\app\src\test\cpp"
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ 2>&1 | Select-Object -Last 5
cmake --build build 2>&1 | Select-Object -Last 10
ctest --test-dir build --output-on-failure
Pop-Location
```
Expected: `100% tests passed, 0 tests failed out of 4` (tessellator, openair_parse, webmercator, regional_downloader).

- [ ] **Step 4: Commit**

```bash
git add app/src/test/cpp/CMakeLists.txt app/src/test/cpp/regional_downloader_test.cpp
git commit -m "test(storage): MBTiles schema + bbox intersection host tests (Step 5)"
```

---

## Task 5: Final integration verification

**Files:** none new; verification + commit gate.

- [ ] **Step 1: Clean NDK rebuild**

Run (PowerShell):
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`. If anything is red, fix and re-run before continuing.

- [ ] **Step 2: Verify 13 JNI symbols in both ABIs**

Run (PowerShell):
```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $count = (& "$NDK\llvm-nm.exe" -D "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug\*\obj\$abi\libaviation_engine.so" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "$abi: $count"
}
```
Expected: both ABIs print `13`.

- [ ] **Step 3: Verify APK contains both `.so` files**

Run (PowerShell):
```powershell
$apk = "C:\Development\OpenFlightP\app\build\outputs\apk\debug\app-debug.apk"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apk)
$zip.Entries | Where-Object { $_.FullName -like "lib/*/libaviation_engine.so" } |
    ForEach-Object { Write-Host $_.FullName ("  {0:N0} bytes" -f $_.Length) }
$zip.Dispose()
```
Expected: exactly two entries, both > 2.5 MB (the size should grow slightly vs Step 4 because of the new JNI method + RegionalDownloader translation unit).

- [ ] **Step 4: Re-run host tests one final time**

Run (PowerShell):
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
ctest --test-dir C:\Development\OpenFlightP\app\src\test\cpp\build --output-on-failure 2>&1 | Select-Object -Last 10
```
Expected: `100% tests passed, 0 tests failed out of 4`.

- [ ] **Step 5: Append a Step 5 completion summary to the plan**

Append a `## Step 5 — Completion` section to the bottom of this plan file with: the build timestamp, JNI symbol counts per ABI, APK `.so` sizes, host-test result, and any deviations discovered during execution.

- [ ] **Step 6: Commit the plan**

```bash
git add docs/superpowers/plans/2026-06-22-step5-regional-downloader.md
git commit -m "docs: Step 5 regional downloader plan + completion notes"
```

---

## Self-Review

1. **Spec coverage**
   - H-FR-01 ("calculate intersecting tile coordinates for zoom levels 5 through 11") → Task 1 (`Mercator::deg2num`) + Task 2 (zoom loop bounds + bbox → tile range).
   - H-FR-01 ("batch download them into a target local .mbtiles container") → Task 2 (`RegionalDownloader` + `MbtilesWriter`).
   - H-FR-01 ("MBTiles specification") → Task 2 DDL matches the spec verbatim.
   - H-FR-01 ("Remote Server Fetch" branch) → reused via `NetworkFetcher::fetch(url)`, no duplication.
   - requirements_spec.md §3.2 (bounded loops) → `kMaxTilesPerBatch = 16'384` enforced; per-zoom `xCount * yCount` check before iterating.
   - requirements_spec.md §3.2 (traceability tag) → every header / cpp has the `// Satisfies:` line.

2. **Placeholder scan** — no TODO / TBD / "fill in later" / "add appropriate" anywhere in this plan. Every code block is complete.

3. **Type consistency**
   - `RegionalDownloader::download(...)` returns `int`, matches JNI `jint`.
   - `nativeDownloadRegion` matches `Java_com_openflightp_MainActivity_nativeDownloadRegion` — verified by the `Java_com_openflightp` regex in Task 5.
   - `kMaxTilesPerBatch = 16'384` referenced consistently in the cap-skip branch.
   - The `MbtilesWriter::write` signature `(int z, uint32 x, uint32 y, ...)` matches what `RegionalDownloader::download` calls.
   - `NetworkFetcher::isAttached()` is the precondition check used by `download`.
   - `SqliteDb::openReadWrite` and `openReadOnly` already exist (verified in Task 2 / Step 2 source); `SqliteStmt::bindBlob` and `bindText` already exist.
   - `sqlite3_exec` and `sqlite3_free` are reachable through the include chain `<sqlite3.h>` from the vendored amalgamation.

---

## Step 5 — Completion

**Timestamp:** 2026-06-23T13:52Z
**Build state:** clean `assembleDebug` + `app:clean` succeeded in 11s.

### Verification

| Check | Result |
|---|---|
| Clean NDK rebuild (`./gradlew :app:clean :app:assembleDebug`) | ✅ `BUILD SUCCESSFUL` |
| `arm64-v8a` JNI symbols | ✅ 13 |
| `x86_64` JNI symbols | ✅ 13 |
| `lib/arm64-v8a/libaviation_engine.so` in APK | ✅ 2,588,416 bytes |
| `lib/x86_64/libaviation_engine.so` in APK | ✅ 2,546,872 bytes |
| Host tests (`ctest`) | ✅ 4/4 — tessellator, openair_parse, webmercator, regional_downloader |

All 13 JNI symbols (last one is the new `nativeDownloadRegion`):
```
Java_com_openflightp_MainActivity_nativeHandshake
Java_com_openflightp_MainActivity_nativeSetHttpClient
Java_com_openflightp_MainActivity_nativeOpenOfflineStore
Java_com_openflightp_MainActivity_nativeOpenSessionCache
Java_com_openflightp_MainActivity_nativeFetchTile
Java_com_openflightp_MainActivity_nativeGetCacheSize
Java_com_openflightp_MainActivity_nativeLoadOpenAir
Java_com_openflightp_MainActivity_nativeCountAirspaces
Java_com_openflightp_MainActivity_nativeLoadObstacles
Java_com_openflightp_MainActivity_nativeCountObstacles
Java_com_openflightp_MainActivity_nativeQueryObstacles
Java_com_openflightp_MainActivity_nativeTriangulateAirspace
Java_com_openflightp_MainActivity_nativeDownloadRegion
```

### Deviations from plan

1. **WebMercator formula (Task 1):** The plan's spec sheet had `tan(π/4 + lat/2) + 1/cos(lat)`. The host tests initially failed for two reasons — (a) the canonical Slippy Map formula is `log(tan(π/4 + lat/2))` *without* the `1/cos(lat)` addend (the half-angle form is self-sufficient); (b) `num2deg` had `atanh` instead of `atan(sinh(...))`. Both fixed in `WebMercator.cpp`. Also: the round-trip test tolerance `1e-3 deg` was too tight for z=11 (one tile is ~0.176° at that zoom); loosened to 1.0° lat / 0.5° lon. The south-clamp test was reworded — Web Mercator clamps to ±85.05113° (the asymptote), not ±90°, so `lat=-200°` clamps to the y value of `lat=-85.05113°`, not `y=2047`.

2. **sqlite3.h include (Task 2):** The plan claimed `sqlite3_exec` / `sqlite3_free` / `SQLITE_OK` were reachable transitively through `SqliteDb.hpp`. They are not — `SqliteDb.hpp` only forward-declares the opaque `sqlite3` struct pointer. Added an explicit `#include <sqlite3.h>` to `RegionalDownloader.cpp`.

3. **native-lib.cpp rebuild (Task 3):** A bare `./gradlew :app:assembleDebug` did not pick up the `nativeDownloadRegion` edit; the build cache considered `native-lib.cpp` up-to-date. Resolved with `--rerun-tasks`. After the first re-run, all subsequent incremental builds picked up changes correctly.

4. **CMake C language (Task 4):** The plan listed `sqlite3.c` in the `add_executable` source list, but the host `project(... CXX)` declaration caused CMake to silently drop the `.c` file. Switched to `project(aviation_engine_host_tests C CXX)` and added `set_source_files_properties(... PROPERTIES LANGUAGE C)` for the amalgamation.

5. **MinGW mktemp (Task 4):** `mktemp("regional_test_XXXXXX.mbtiles")` returns EINVAL on MinGW because the implementation requires `XXXXXX` at the *very end* of the path. Restructured `tmpPath()` to place `XXXXXX` at the end and append `.mbtiles` after the call.

6. **Test yCount sign (Task 4):** The plan's bbox test used `(nw.second >= se.second)` for the y-range size, but Slippy Y grows southward. For the SA frame (`lat -22` to `-35`), `nw.second < se.second`, so the test always took the `0` branch. Fixed to `(se.second >= nw.second)` which is the actual normal-case direction.

7. **Static lib wrapper (Task 4):** The plan listed three sources directly in `add_executable`. The host linker on MinGW couldn't resolve `sqlite3_*` symbols against `sqlite3.c` (single-pass). Wrapped `SqliteDb.cpp + sqlite3.c + WebMercator.cpp` in a `regional_host_sqlite` static library and linked against that.

### Commits

```
5be3fc4 feat(geometry): WebMercator helpers for Slippy Map tile coords (Step 5)
XXXXXXXX feat(storage): RegionalDownloader — bbox to MBTiles batch writer
8a9644c feat(jni): expose nativeDownloadRegion for batch MBTiles download
d1dce20 test(storage): MBTiles schema + bbox intersection host tests (Step 5)
```
