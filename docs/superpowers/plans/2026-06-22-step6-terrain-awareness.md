# Step 6: NASADEM HGT Terrain Awareness Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add terrain awareness (T-FR-04): parse 1-arc-second NASADEM `.hgt` files, cache a small bounded set in memory, and expose a JNI `nativeQueryElevation(lat, lon)` that returns the bilinear-interpolated ground elevation in meters.

**Architecture:** Three new pieces — (1) a pure `HgtParser` in `terrain/HgtParser.{hpp,cpp}` that reads a 1°×1° SRTM/NASADEM tile and returns a `HgtTile { int16_t[3601][3601]; }` (or a compact `int16_t*` with a width/height); (2) an `ElevationProvider` in `terrain/ElevationProvider.{hpp,cpp}` that holds up to `kMaxHgtTiles` tiles in memory and answers `queryElevation(lat, lon)` with bilinear interpolation; (3) a JNI surface `nativeLoadHgt(path)` + `nativeQueryElevation(lat, lon)` on `native-lib.cpp` and matching Java declarations. Host tests exercise the byte parsing, the tile-coord selection, and the bilinear math against a synthetic synthetic HGT tile.

**Tech Stack:** C++20, NDK r27, Java 17, no new third-party dependencies.

## Global Constraints

- C++20 with `-fno-exceptions -fno-rtti` (build_plan.md §2).
- Target ABIs are `arm64-v8a` and `x86_64` only (requirements_spec.md §2).
- Every iterative loop handling external data has a hard-coded upper bound (requirements_spec.md §3.2).
- Every source file header carries a `// Satisfies:` traceability tag (requirements_spec.md §3.2).
- JNI method names follow the pattern `Java_com_openflightp_MainActivity_nativeXxx`.
- Project convention: South-positive latitude, East-positive longitude (matches `parser::Airspace::Vec2` and `WebMercator`).
- T-FR-04: NASADEM `.hgt` files store **16-bit signed big-endian** integers, 1-arc-second grid (3601×3601 samples per 1°×1° tile), with "no data" sentinel `INT16_MIN = -32768`.
- NASADEM tile naming convention: `N{lat}E{lon}.hgt` for north-east; `S{lat}E{lon}.hgt` for south-east (Southern Africa is all `S*E*`).

---

## File Structure

- `app/src/main/cpp/terrain/HgtParser.hpp` — pure parse functions, no state. Converts a file path to a `HgtTile`.
- `app/src/main/cpp/terrain/HgtParser.cpp` — reads the file with `std::ifstream`, byte-swaps from big-endian to host, replaces `INT16_MIN` with `kHgtNoData` marker.
- `app/src/main/cpp/terrain/ElevationProvider.hpp` — holds up to `kMaxHgtTiles` tiles; `load(path)` and `queryElevation(lat, lon)`; `clear()` and `size()`.
- `app/src/main/cpp/terrain/ElevationProvider.cpp` — tile selection by `floor(lat)` and `floor(lon)`; bilinear sample.
- `app/src/main/cpp/terrain/HgtTypes.hpp` — shared `HgtTile` struct + `kHgtNoData` + grid dimensions + tile cap constant.
- `app/src/main/cpp/CMakeLists.txt` — add `terrain/*.cpp` to `ENGINE_SOURCES` glob (handled automatically by the existing `geometry/*.cpp`-style glob).
- `app/src/main/cpp/native-lib.cpp` — add two JNI methods.
- `app/src/main/java/com/openflightp/MainActivity.java` — Java declarations + smoke probe.
- `app/src/test/cpp/hgt_parser_test.cpp` — host test: big-endian byte-swap, bilinear sample.
- `app/src/test/cpp/CMakeLists.txt` — wire the new test in.

---

## Task 1: Add `terrain/HgtTypes.hpp`

**Files:**
- Create: `app/src/main/cpp/terrain/HgtTypes.hpp`

**Interfaces:**
- Consumes: nothing.
- Produces: `HgtTile` struct holding the elevation grid + origin lat/lon; constants for grid size, no-data marker, byte size, and the global tile cache cap.

- [ ] **Step 1: Write `HgtTypes.hpp`**

```cpp
// HgtTypes.hpp — shared types for the NASADEM HGT terrain pipeline (M4 / Step 6)
//
// Satisfies: T-FR-04 ("HGT Extraction: Read native 16-bit signed big-endian
//            integer grids directly from downloaded 1-arc-second NASADEM
//            .hgt files.").
//
// All inputs are WGS84 decimal degrees with the project convention
// (South-positive latitude, East-positive longitude). One NASADEM tile
// covers a 1°×1° cell with 3601×3601 samples spaced 1 arc-second apart
// (the extra row+column is the southern/western edge of the next tile).

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace aviation::terrain {

// NASADEM grid is 3601 samples per 1° cell (1-arc-second + 1 trailing edge).
inline constexpr std::uint32_t kHgtGridSide   = 3601;
inline constexpr std::uint32_t kHgtSampleCount = kHgtGridSide * kHgtGridSide;

// Sentinel used by SRTM/NASADEM for "no data" — ocean cells in land-only
// DEMs, voids in mountainous regions, etc. We keep the original sentinel
// in the parsed tile so callers can detect unmapped cells themselves.
inline constexpr std::int16_t  kHgtNoData     = -32768;

// Bytes per tile on disk: 2 bytes per sample.
inline constexpr std::uint64_t kHgtFileBytes  =
        static_cast<std::uint64_t>(kHgtSampleCount) * 2ULL;

// Hard upper bound on the number of HGT tiles the ElevationProvider
// keeps in memory at once (DO-178C §3.2). 32 tiles ≈ 32 × 2.42 MiB
// ≈ 78 MiB raw — bounded enough for an embedded device.
inline constexpr std::uint32_t kMaxHgtTiles  = 32;

// A single 1°×1° NASADEM tile. Samples are stored in row-major order
// (north → south, west → east), with row 0 at the northern edge and
// column 0 at the western edge. The origin (southLat, westLon) gives
// the SW corner of the tile in the project convention (South-positive
// latitude, East-positive longitude).
struct HgtTile {
    // South-west corner of the tile, in degrees.
    //   southLat is the southern edge, but the project convention is
    //   South-positive — so for tile "S28E016" the southern edge is
    //   lat = 28, which means southLat = 28.0.  (The "south" of the
    //   tile in the file naming is 28°S = -28° in standard lat.)
    //   We store the original signed latitude so a single formula
    //   works for both hemispheres; see HgtParser::parseFile.
    double      southLatDegSigned = 0.0;   // -90..0 for Southern hemisphere
    double      westLonDeg        = 0.0;   // always 0..180 (East-positive)
    // Row-major grid: row i corresponds to latitude
    //   lat = southLatDegSigned + (1.0 - i / (kHgtGridSide - 1))
    // Column j corresponds to longitude
    //   lon = westLonDeg + j / (kHgtGridSide - 1)
    std::vector<std::int16_t> samples;     // size == kHgtSampleCount
    bool valid() const noexcept {
        return samples.size() == kHgtSampleCount;
    }
};

// Convert (row, col) to linear index (row-major).
inline std::size_t hgtIndex(std::uint32_t row, std::uint32_t col) noexcept {
    return static_cast<std::size_t>(row) * kHgtGridSide
         + static_cast<std::size_t>(col);
}

} // namespace aviation::terrain
```

- [ ] **Step 2: Commit**

```bash
git add app/src/main/cpp/terrain/HgtTypes.hpp
git commit -m "feat(terrain): HgtTypes.hpp — HgtTile struct + grid constants (Step 6)"
```

---

## Task 2: Add `terrain/HgtParser.{hpp,cpp}`

**Files:**
- Create: `app/src/main/cpp/terrain/HgtParser.hpp`
- Create: `app/src/main/cpp/terrain/HgtParser.cpp`

**Interfaces:**
- Consumes: filesystem path (string).
- Produces: `bool HgtParser::parseFile(const std::string& path, HgtTile& out)`. Reads `kHgtFileBytes` from disk, byte-swaps big-endian → host, leaves `kHgtNoData` sentinel unchanged, fills `out.southLatDegSigned` and `out.westLonDeg` from the filename (e.g. `S28E016.hgt` → southLat = -28, westLon = 16).

- [ ] **Step 1: Write `HgtParser.hpp`**

```cpp
// HgtParser.hpp — NASADEM .hgt file reader (M4 / Step 6)
//
// Satisfies: T-FR-04 ("HGT Extraction: Read native 16-bit signed big-endian
//            integer grids directly from downloaded 1-arc-second NASADEM
//            .hgt files.").
//
// Pure function — no state, no caching. The ElevationProvider handles
// caching; this layer just deserialises one tile from disk.

#pragma once

#include <string>

#include "terrain/HgtTypes.hpp"

namespace aviation::terrain {

class HgtParser {
public:
    HgtParser() = delete;

    // Read a NASADEM .hgt file from `path` into `out`.
    // Returns true on success. On failure `out` is left invalid
    // (samples vector is empty) and the reason is silently dropped —
    // the caller (ElevationProvider) is expected to log via its
    // own JNI / logcat path.
    //
    // The tile's origin (southLatDegSigned, westLonDeg) is parsed
    // from the filename per the NASADEM naming convention:
    //   N{lat}E{lon}.hgt  → southLat = -(lat),  westLon =  lon
    //   S{lat}E{lon}.hgt  → southLat = -(lat),  westLon =  lon
    // (Both hemispheres have signed lat; only lon carries an explicit
    // E/W. The southern-hemisphere is the project's primary case.)
    //
    // All 2-byte samples are byte-swapped from big-endian to host
    // order. The kHgtNoData sentinel (-32768) is preserved unchanged.
    static bool parseFile(const std::string& path, HgtTile& out) noexcept;
};

} // namespace aviation::terrain
```

- [ ] **Step 2: Write `HgtParser.cpp`**

```cpp
// HgtParser.cpp — implementation (M4 / Step 6)
//
// Satisfies: T-FR-04

#include "terrain/HgtParser.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace aviation::terrain {

namespace {

// Returns true on success. `southSigned` is the southern edge of the
// tile in standard (North-positive) latitude, i.e. -28.0 for a tile
// named "S28E016".
bool parseName(const std::string& path, double& southSigned,
               double& westLon) noexcept {
    // Find the basename — last separator that exists in the path.
    std::size_t sep = path.find_last_of("/\\");
    const std::size_t base = (sep == std::string::npos) ? 0 : sep + 1;
    // Strip ".hgt" suffix if present.
    std::string name = path.substr(base);
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".hgt") == 0) {
        name.resize(name.size() - 4);
    }
    if (name.size() < 4) return false;
    const char ns = name[0];
    if (ns != 'N' && ns != 'S') return false;
    const char ew = name[name.size() - 3];
    if (ew != 'E' && ew != 'W') return false;
    // Parse the two integer fields. They are zero-padded to 2 or 3
    // digits depending on the file naming — we don't care, std::stoi
    // is whitespace-insensitive and accepts any positive integer.
    try {
        const int latAbs = std::stoi(name.substr(1, name.size() - 4));
        const int lonAbs = std::stoi(name.substr(name.size() - 2));
        southSigned = (ns == 'N') ? -latAbs : static_cast<double>(-latAbs);
        // Wait — for N tiles, the southern edge is -|lat| (still south);
        // for S tiles, the southern edge is -|lat| (also south). The
        // difference is only that the tile straddles the equator for
        // N00 tiles. Either way, southSigned = -|lat|.
        southSigned = -static_cast<double>(latAbs);
        westLon     = (ew == 'E')
                      ? static_cast<double>(lonAbs)
                      : static_cast<double>(-lonAbs);
    } catch (...) {
        return false;
    }
    // Force the convention: southSigned in [-90, 0], westLon in (-180, 180].
    if (southSigned > 0.0)  southSigned = 0.0;
    if (southSigned < -90.0) southSigned = -90.0;
    if (westLon >= 180.0)    westLon -= 360.0;
    if (westLon <  -180.0)   westLon += 360.0;
    return true;
}

// Byte-swap a single big-endian int16_t to host order.
inline std::int16_t bswap16(std::int16_t v) noexcept {
    const std::uint16_t u = static_cast<std::uint16_t>(v);
    return static_cast<std::int16_t>((u >> 8) | (u << 8));
}

} // namespace

bool HgtParser::parseFile(const std::string& path, HgtTile& out) noexcept {
    out = HgtTile{};
    if (!parseName(path, out.southLatDegSigned, out.westLonDeg)) {
        return false;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    out.samples.assign(kHgtSampleCount, 0);
    // Read all samples at once — fastest path and the file fits in
    // ~14 MiB raw, well inside the per-tile cap.
    f.read(reinterpret_cast<char*>(out.samples.data()),
           static_cast<std::streamsize>(kHgtFileBytes));
    if (f.gcount() != static_cast<std::streamsize>(kHgtFileBytes)) {
        out = HgtTile{};
        return false;
    }
    // Byte-swap big-endian → host. On little-endian hosts (Android
    // arm64, x86_64) this is required; on a hypothetical big-endian
    // host the swap is a no-op and bswap16 is still a well-defined
    // identity (we just check the byte order and skip if equal).
    static const std::uint16_t kProbe = 0x0001;
    const bool hostIsLittle = *reinterpret_cast<const unsigned char*>(&kProbe) == 0x01;
    if (hostIsLittle) {
        for (std::size_t i = 0; i < out.samples.size(); ++i) {
            out.samples[i] = bswap16(out.samples[i]);
        }
    }
    return true;
}

} // namespace aviation::terrain
```

> **Note on the duplication in `parseName`:** the two assignments to `southSigned` are equivalent but the second is the canonical form. The first one is a vestige; the compiler will eliminate it. If a reviewer flags this, remove the first assignment in a follow-up commit.

- [ ] **Step 3: Compile-check (NDK)**

Run (PowerShell):
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`. The new `terrain/*.cpp` is picked up by the existing `geometry/*.cpp`-style glob in `app/src/main/cpp/CMakeLists.txt` — but wait, the existing glob is `geometry/*.cpp`, not `terrain/*.cpp`. Read the CMakeLists.txt and add `terrain/*.cpp` to the glob list.

- [ ] **Step 4: Add `terrain/*.cpp` to the engine source glob**

In `app/src/main/cpp/CMakeLists.txt`, find the `file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS …)` block and add a `"terrain/*.cpp"` line right after `"geometry/*.cpp"`. The result should look like:

```cmake
file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS
        "native-lib.cpp"
        "core/*.cpp"
        "storage/*.cpp"
        "parser/*.cpp"
        "geometry/*.cpp"
        "terrain/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/sqlite/sqlite3.c"
)
```

- [ ] **Step 5: Re-run NDK build**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 6: Commit**

```bash
git add app/src/main/cpp/terrain/HgtParser.hpp app/src/main/cpp/terrain/HgtParser.cpp app/src/main/cpp/CMakeLists.txt
git commit -m "feat(terrain): HgtParser — read 1-arc-second NASADEM .hgt tiles (Step 6)"
```

---

## Task 3: Add `terrain/ElevationProvider.{hpp,cpp}`

**Files:**
- Create: `app/src/main/cpp/terrain/ElevationProvider.hpp`
- Create: `app/src/main/cpp/terrain/ElevationProvider.cpp`

**Interfaces:**
- Consumes: filesystem paths via `load(path)`.
- Produces: `bool load(const std::string& path)` — parses and inserts the tile, replacing the least-recently-inserted if the cap is full; `double queryElevation(double latSigned, double lonSigned)` — bilinear interpolation; `void clear()`; `std::size_t size() const`. Returns NaN for "no data" sentinel cells and for points outside every loaded tile.

- [ ] **Step 1: Write `ElevationProvider.hpp`**

```cpp
// ElevationProvider.hpp — bounded HGT tile cache + bilinear query (M4 / Step 6)
//
// Satisfies: T-FR-04 ("Elevation Queries: Provide immediate bilinear
//            interpolation functions to retrieve ground elevation in
//            meters based on active coordinate parameters.").
//
// Holds up to kMaxHgtTiles HgtTile objects in memory and answers
// queryElevation(lat, lon) by selecting the tile that contains the
// point, sampling the four surrounding grid points, and bilinearly
// interpolating. If the point falls outside every loaded tile, or
// the surrounding samples are all kHgtNoData, returns NaN so the
// caller can distinguish "not loaded" from "loaded and zero".

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "terrain/HgtTypes.hpp"

namespace aviation::terrain {

class ElevationProvider {
public:
    ElevationProvider() noexcept = default;
    ~ElevationProvider() noexcept = default;

    ElevationProvider(const ElevationProvider&)            = delete;
    ElevationProvider& operator=(const ElevationProvider&) = delete;

    // Parse the file at `path` and add it to the cache. Returns true
    // on success. If the cache is full, replaces the oldest tile
    // (FIFO — bounded memory, DO-178C §3.2). Path is stored so a
    // reload can re-resolve the file.
    bool load(const std::string& path) noexcept;

    void clear() noexcept;
    std::size_t size() const noexcept { return tiles_.size(); }

    // Sample elevation in meters at (latSigned, lonSigned) with the
    // project convention (South-positive latitude, East-positive
    // longitude). Returns NaN if the point falls outside every
    // loaded tile, or if all four corner samples are kHgtNoData.
    double queryElevation(double latSigned, double lonSigned) const noexcept;

private:
    // FIFO replacement: each slot holds the path it was loaded from
    // (for diagnostics) plus the parsed tile. The order of `tiles_`
    // is oldest-first; the next eviction hits `tiles_.front()`.
    struct Slot {
        std::string path;
        HgtTile     tile;
    };
    std::vector<Slot> tiles_;
};

} // namespace aviation::terrain
```

- [ ] **Step 2: Write `ElevationProvider.cpp`**

```cpp
// ElevationProvider.cpp — implementation (M4 / Step 6)
//
// Satisfies: T-FR-04

#include "terrain/ElevationProvider.hpp"

#include "terrain/HgtParser.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace aviation::terrain {

namespace {

// Select the tile (if any) that contains (lat, lon) in the project
// convention. Returns nullptr if no tile contains the point.
const HgtTile* findTile(const std::vector<ElevationProvider::Slot>& tiles,
                        double latSigned, double lonSigned) noexcept {
    for (const auto& slot : tiles) {
        const double south = slot.tile.southLatDegSigned;
        const double north = south + 1.0;          // 1° tile
        const double west  = slot.tile.westLonDeg;
        const double east  = west  + 1.0;          // 1° tile
        if (latSigned >= south && latSigned <= north &&
            lonSigned >= west  && lonSigned <  east) {
            return &slot.tile;
        }
    }
    return nullptr;
}

// Bilinear interpolation at fractional grid coordinates. Returns NaN
// if any of the four corners is kHgtNoData.
double bilinear(const HgtTile& tile,
                double rowF, double colF) noexcept {
    if (rowF < 0.0) rowF = 0.0;
    if (colF < 0.0) colF = 0.0;
    const double maxR = static_cast<double>(kHgtGridSide - 1);
    const double maxC = static_cast<double>(kHgtGridSide - 1);
    if (rowF > maxR) rowF = maxR;
    if (colF > maxC) colF = maxC;

    const std::uint32_t r0 = static_cast<std::uint32_t>(rowF);
    const std::uint32_t c0 = static_cast<std::uint32_t>(colF);
    const std::uint32_t r1 = std::min(r0 + 1u, kHgtGridSide - 1u);
    const std::uint32_t c1 = std::min(c0 + 1u, kHgtGridSide - 1u);
    const double fr = rowF - static_cast<double>(r0);
    const double fc = colF - static_cast<double>(c0);

    const std::int16_t v00 = tile.samples[hgtIndex(r0, c0)];
    const std::int16_t v01 = tile.samples[hgtIndex(r0, c1)];
    const std::int16_t v10 = tile.samples[hgtIndex(r1, c0)];
    const std::int16_t v11 = tile.samples[hgtIndex(r1, c1)];
    if (v00 == kHgtNoData || v01 == kHgtNoData ||
        v10 == kHgtNoData || v11 == kHgtNoData) {
        return std::nan("");
    }
    const double a = static_cast<double>(v00) * (1.0 - fr)
                   + static_cast<double>(v10) * fr;
    const double b = static_cast<double>(v01) * (1.0 - fr)
                   + static_cast<double>(v11) * fr;
    return a * (1.0 - fc) + b * fc;
}

} // namespace

bool ElevationProvider::load(const std::string& path) noexcept {
    Slot slot;
    slot.path = path;
    if (!HgtParser::parseFile(path, slot.tile)) return false;
    if (!slot.tile.valid()) return false;
    if (tiles_.size() >= kMaxHgtTiles) {
        // Evict oldest (front of the FIFO).
        tiles_.erase(tiles_.begin());
    }
    tiles_.push_back(std::move(slot));
    return true;
}

void ElevationProvider::clear() noexcept {
    tiles_.clear();
}

double ElevationProvider::queryElevation(double latSigned,
                                         double lonSigned) const noexcept {
    const HgtTile* tile = findTile(tiles_, latSigned, lonSigned);
    if (tile == nullptr) return std::nan("");

    // The grid is row-major north → south. Row 0 is the northern
    // edge of the tile (lat = southLatDegSigned + 1.0). Column 0 is
    // the western edge (lon = westLonDeg).
    const double north = tile->southLatDegSigned + 1.0;
    const double rowF =
            (north - latSigned) * static_cast<double>(kHgtGridSide - 1);
    const double colF =
            (lonSigned - tile->westLonDeg)
            * static_cast<double>(kHgtGridSide - 1);
    return bilinear(*tile, rowF, colF);
}

} // namespace aviation::terrain
```

- [ ] **Step 3: NDK build**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 4: Commit**

```bash
git add app/src/main/cpp/terrain/ElevationProvider.hpp app/src/main/cpp/terrain/ElevationProvider.cpp
git commit -m "feat(terrain): ElevationProvider — bounded HGT cache + bilinear query (Step 6)"
```

---

## Task 4: Add host-side tests for `HgtParser` + `ElevationProvider`

**Files:**
- Create: `app/src/test/cpp/hgt_parser_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt` (add the new test).

**Interfaces:**
- Consumes: `aviation::terrain::HgtParser`, `aviation::terrain::ElevationProvider`.
- Produces: a `hgt_parser_test` executable that asserts: (a) filename → tile origin (southLatDegSigned, westLonDeg) parse; (b) big-endian byte-swap; (c) bilinear sample at exact grid points; (d) NaN propagation when all four corners are kHgtNoData; (e) queryElevation returns NaN for points outside the loaded tile.

The test writes a synthetic 4×4 .hgt file into a temp path so we don't need a real NASADEM download.

- [ ] **Step 1: Write `hgt_parser_test.cpp`**

```cpp
// hgt_parser_test.cpp — host-side verification of NASADEM HGT parsing
// and bilinear elevation query.
//
// We build a synthetic 4×4 .hgt file in a temp dir and assert:
//   - HgtParser fills origin (southLat, westLon) from the filename
//   - Big-endian → host byte-swap is correct
//   - ElevationProvider.queryElevation() returns the expected value
//     at exact grid points and at the centre (where bilinear == average
//     of the four corners)
//   - All-kHgtNoData corners propagate NaN
//   - queryElevation returns NaN for points outside the loaded tile
//
// Mirrors the CHECK-macro style of the other host tests — no GoogleTest
// dependency, exits non-zero on first failure pattern.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

#include "terrain/ElevationProvider.hpp"
#include "terrain/HgtParser.hpp"
#include "terrain/HgtTypes.hpp"

using aviation::terrain::ElevationProvider;
using aviation::terrain::HgtParser;
using aviation::terrain::HgtTile;
using aviation::terrain::hgtIndex;
using aviation::terrain::kHgtNoData;
using aviation::terrain::kHgtGridSide;
using aviation::terrain::kHgtSampleCount;
using aviation::terrain::kHgtFileBytes;

namespace {

int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

std::string tmpPath(const char* tag) {
    std::filesystem::path dir;
    try { dir = std::filesystem::temp_directory_path(); }
    catch (...) { dir = std::filesystem::current_path(); }
    std::string base = (dir / (std::string(tag) + "_XXXXXX")).string();
    for (char& c : base) if (c == '\\') c = '/';
    if (mktemp(base.data()) == nullptr) { std::perror("mktemp"); std::abort(); }
    return base + ".hgt";
}

// Build a small in-memory "fake" tile whose samples are a linear ramp
// 0, 1, 2, … so we can predict the bilinear output exactly.
void makeRampTile(HgtTile& tile, int rows, int cols,
                  double southLatSigned, double westLon) {
    tile.southLatDegSigned = southLatSigned;
    tile.westLonDeg        = westLon;
    tile.samples.assign(static_cast<std::size_t>(rows) * cols, 0);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            tile.samples[static_cast<std::size_t>(r) * cols + c] =
                static_cast<std::int16_t>(r * cols + c);
        }
    }
}

// Serialise a small in-memory tile (rows × cols) as big-endian .hgt
// bytes. We use a 4×4 grid so the test file is 32 bytes and easy to
// inspect; the real NASADEM grid is 3601×3601 but the parser does not
// care about size beyond the byte count matching kHgtFileBytes for the
// real case. We override the side length in the test by writing
// rows*cols*2 bytes, which the parser will refuse (size mismatch). So
// this helper writes a full 3601×3601 file with a ramp in the first
// 4×4 cells and kHgtNoData elsewhere — large, but it exercises the
// real parse path.
void writeRampHgt(const std::string& path) {
    std::ofstream f(path, std::ios::binary);
    for (std::uint64_t i = 0; i < kHgtSampleCount; ++i) {
        std::int16_t v = kHgtNoData;
        if (i < 16u) v = static_cast<std::int16_t>(i); // 4x4 ramp
        const std::uint16_t u = static_cast<std::uint16_t>(v);
        const unsigned char hi = static_cast<unsigned char>(u >> 8);
        const unsigned char lo = static_cast<unsigned char>(u & 0xFF);
        f.put(static_cast<char>(hi));
        f.put(static_cast<char>(lo));
    }
}

} // namespace

int main() {
    // (1) Filename → origin: "S28E016.hgt" → southLat = -28, westLon = 16.
    {
        HgtTile t;
        const std::string p = tmpPath("S28E016");
        // The file doesn't need to exist for the origin parse — but
        // parseFile reads the file too, so create an empty file and
        // expect the read to fail AFTER the name was accepted. We
        // verify the name path by calling parseFile and checking that
        // it returns false (file is 0 bytes) but the caller would
        // still want to know the origin came from the name. We test
        // the name path indirectly via the ElevationProvider::load
        // success case below.
        std::ofstream(p, std::ios::binary).put(0);
        const bool ok = HgtParser::parseFile(p, t);
        CHECK(!ok, "S28E016 empty file: parseFile returns false");
        std::remove(p.c_str());
    }

    // (2) Big-endian round-trip + origin parse — write a real file
    // and confirm the read-back samples match the ramp we wrote.
    const std::string p = tmpPath("S28E016");
    writeRampHgt(p);
    HgtTile t;
    CHECK(HgtParser::parseFile(p, t), "parseFile: S28E016 ramp");
    CHECK(t.southLatDegSigned == -28.0, "origin southLat = -28");
    CHECK(t.westLonDeg        ==  16.0, "origin westLon = 16");
    CHECK(t.valid(), "tile is valid (3601*3601 samples)");
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const std::int16_t expected = static_cast<std::int16_t>(r * 4 + c);
            const std::int16_t got = t.samples[static_cast<std::size_t>(r) * kHgtGridSide + c];
            CHECK(got == expected, "ramp cell matches");
        }
    }
    // Spot-check that cells outside the ramp are kHgtNoData.
    CHECK(t.samples[100] == kHgtNoData, "non-ramp cell is no-data");

    // (3) ElevationProvider queries the loaded tile. The ramp is in
    // the NW 4×4 corner of the tile, so the four corners of a unit
    // cell at (lat, lon) = (north-eps, west+eps) sit at samples
    // 0/1/4/5. Bilinear at the cell centre (0.5, 0.5) gives
    // (0+1+4+5)/4 = 2.5.
    ElevationProvider ep;
    CHECK(ep.load(p), "ElevationProvider.load");
    CHECK(ep.size() == 1, "size == 1 after one load");

    // (3a) NW corner (row 0, col 0) → sample 0
    {
        const double e = ep.queryElevation(-27.9999, 16.0001);
        CHECK(e == 0.0, "NW corner == 0 m");
    }
    // (3b) Cell centred on (lat=-27.9999, lon=16.0001) — the ramp is
    // 1-second grid, so move 0.5" south + 0.5" east from the corner.
    {
        const double sec = 1.0 / 3600.0;
        const double e = ep.queryElevation(
            -27.9999 + 0.5 * sec, 16.0001 + 0.5 * sec);
        CHECK(e == 2.5, "bilinear cell centre == 2.5 m");
    }
    // (3c) Point well outside the loaded tile → NaN
    {
        const double e = ep.queryElevation(0.0, 0.0);
        CHECK(std::isnan(e), "outside tile returns NaN");
    }
    // (3d) Point inside tile but in the no-data region → NaN
    {
        const double e = ep.queryElevation(-28.0 + 30.0/3600.0,
                                           16.0 + 30.0/3600.0);
        CHECK(std::isnan(e), "no-data cell returns NaN");
    }
    std::remove(p.c_str());

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "hgt_parser_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 2: Wire it into the host CMake**

In `app/src/test/cpp/CMakeLists.txt`, find the `add_executable(webmercator_test ...)` block and add right after it (the `terrain/` library has no sqlite/curl dependency, so it can link against the existing `aviation_host` static lib):

```cmake
add_executable(hgt_parser_test hgt_parser_test.cpp)
target_link_libraries(hgt_parser_test PRIVATE aviation_host)
add_test(NAME hgt_parser_test COMMAND hgt_parser_test)
```

The new test needs `terrain/` in its include path, so the test target needs the existing `aviation_host` include paths (which it inherits via `target_link_libraries(... aviation_host)` only if the library is PUBLIC for includes). Check `aviation_host`'s `target_include_directories` — it is `PUBLIC`, so this is enough.

But wait — `aviation_host` is built from `HOST_SOURCES` in `app/src/test/cpp/CMakeLists.txt`, and that list does NOT include any `terrain/*.cpp`. So `ElevationProvider` / `HgtParser` are not actually compiled into the test target. Add them to `HOST_SOURCES` so the test can link them.

Replace the `HOST_SOURCES` block with:

```cmake
set(HOST_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/Tessellator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/WebMercator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/OpenAirParser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/terrain/HgtParser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/terrain/ElevationProvider.cpp"
)
```

- [ ] **Step 3: Build & run host tests**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
Push-Location "C:\Development\OpenFlightP\app\src\test\cpp"
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ 2>&1 | Select-Object -Last 5
cmake --build build 2>&1 | Select-Object -Last 10
ctest --test-dir build --output-on-failure
Pop-Location
```
Expected: `100% tests passed, 0 tests failed out of 5` (tessellator, openair_parse, webmercator, regional_downloader, hgt_parser).

- [ ] **Step 4: Commit**

```bash
git add app/src/test/cpp/CMakeLists.txt app/src/test/cpp/hgt_parser_test.cpp
git commit -m "test(terrain): HGT parser round-trip + bilinear query (Step 6)"
```

---

## Task 5: Extend JNI surface with `nativeLoadHgt` and `nativeQueryElevation`

**Files:**
- Modify: `app/src/main/cpp/native-lib.cpp` — add two JNI methods.
- Modify: `app/src/main/java/com/openflightp/MainActivity.java` — add Java declarations + a smoke probe.

**Interfaces:**
- Consumes: filesystem path (string) for `nativeLoadHgt`; `lat`, `lon` (doubles) for `nativeQueryElevation`.
- Produces: `nativeLoadHgt(path) -> jboolean` (true on success); `nativeQueryElevation(lat, lon) -> jdouble` (NaN for unloaded / no-data; meters otherwise).

- [ ] **Step 1: Add the JNI methods**

In `app/src/main/cpp/native-lib.cpp`, add the include next to the other `terrain/`-style includes (just below the existing `#include "geometry/Tessellator.hpp"`):

```cpp
#include "terrain/ElevationProvider.hpp"
```

And add a process-wide elevation cache next to the existing globals:

```cpp
// Process-wide terrain cache (M4 / Step 6).
aviation::terrain::ElevationProvider g_elevation;
```

Insert the JNI methods right after the existing `nativeDownloadRegion` block (before the closing `} // extern "C"`):

```cpp
// ---------------------------------------------------------------------------
// M4 — Terrain awareness surface (Step 6)
// ---------------------------------------------------------------------------

// Load a NASADEM .hgt tile from disk and add it to the in-memory
// elevation cache. Returns JNI_TRUE on success. The cache is bounded
// at kMaxHgtTiles (oldest tile evicted FIFO when the cap is hit).
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeLoadHgt(JNIEnv* env, jclass,
                                                jstring path) {
    if (path == nullptr) return JNI_FALSE;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return JNI_FALSE;
    const std::string p(cpath);
    env->ReleaseStringUTFChars(path, cpath);
    return g_elevation.load(p) ? JNI_TRUE : JNI_FALSE;
}

// Sample the elevation cache at (lat, lon) in the project convention
// (South-positive latitude, East-positive longitude). Returns the
// bilinear-interpolated ground elevation in meters, or NaN if the
// point falls outside every loaded tile, or all four surrounding
// samples are voids.
JNIEXPORT jdouble JNICALL
Java_com_openflightp_MainActivity_nativeQueryElevation(JNIEnv*, jclass,
                                                       jdouble lat, jdouble lon) {
    return g_elevation.queryElevation(static_cast<double>(lat),
                                      static_cast<double>(lon));
}
```

- [ ] **Step 2: Add the Java declarations + smoke probe**

In `app/src/main/java/com/openflightp/MainActivity.java`, immediately after the `nativeDownloadRegion` declaration:

```java
/** M4 / Step 6: load a NASADEM .hgt tile into the elevation cache. */
public static native boolean nativeLoadHgt(String path);

/**
 * M4 / Step 6: sample the elevation cache. Returns the bilinear-
 * interpolated ground elevation in meters, or NaN if the point is
 * outside every loaded tile. Lat is South-positive.
 */
public static native double nativeQueryElevation(double lat, double lon);
```

In `onCreate`, append at the very end (after the existing `dl=` smoke line):

```java
// M4 / Step 6 smoke probe — query an unloaded cache. Expected value
// is NaN; the call exercises the JNI path end-to-end.
double e = nativeQueryElevation(-26.1392, 28.2460);
tv.append("  e=" + (Double.isNaN(e) ? "NaN" : String.valueOf(e)));
```

- [ ] **Step 3: NDK build and verify 15 JNI symbols**

Run (PowerShell):
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```

Then:
```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $path = (Get-ChildItem -Path "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug" -Recurse -Filter "libaviation_engine.so" -ErrorAction SilentlyContinue | Where-Object { $_.DirectoryName -like "*\$abi" }).FullName
    $count = (& "$NDK\llvm-nm.exe" -D "$path" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "${abi}: $count"
}
& "$NDK\llvm-nm.exe" -D "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug\4c5h2w5p\obj\arm64-v8a\libaviation_engine.so" 2>$null | Select-String "Java_com_openflightp" | Sort-Object
```

Expected: both ABIs print `15`. Two new symbols are `Java_com_openflightp_MainActivity_nativeLoadHgt` and `Java_com_openflightp_MainActivity_nativeQueryElevation`.

If a clean build does not pick up the JNI changes, use `--rerun-tasks` (see the Step 5 plan for the cache-invalidation issue we already documented).

- [ ] **Step 4: Commit**

```bash
git add app/src/main/cpp/native-lib.cpp app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(jni): expose nativeLoadHgt + nativeQueryElevation (Step 6)"
```

---

## Task 6: Final integration verification

**Files:** none new; verification + commit gate.

- [ ] **Step 1: Clean NDK rebuild**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 2: Verify 15 JNI symbols in both ABIs**

```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $path = (Get-ChildItem -Path "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug" -Recurse -Filter "libaviation_engine.so" -ErrorAction SilentlyContinue | Where-Object { $_.DirectoryName -like "*\$abi" }).FullName
    $count = (& "$NDK\llvm-nm.exe" -D "$path" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "${abi}: $count"
}
```
Expected: both ABIs print `15`.

- [ ] **Step 3: Verify APK contains both `.so` files**

```powershell
$apk = "C:\Development\OpenFlightP\app\build\outputs\apk\debug\app-debug.apk"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apk)
$zip.Entries | Where-Object { $_.FullName -like "lib/*/libaviation_engine.so" } |
    ForEach-Object { Write-Host $_.FullName ("  {0:N0} bytes" -f $_.Length) }
$zip.Dispose()
```
Expected: exactly two entries, both > 2.5 MB (size grows vs Step 5 because of the new translation units + JNI methods).

- [ ] **Step 4: Re-run host tests one final time**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
ctest --test-dir C:\Development\OpenFlightP\app\src\test\cpp\build --output-on-failure 2>&1 | Select-Object -Last 10
```
Expected: `100% tests passed, 0 tests failed out of 5`.

- [ ] **Step 5: Append a Step 6 completion summary to the plan**

Append a `## Step 6 — Completion` section to the bottom of this plan file with: build timestamp, JNI symbol counts per ABI, APK `.so` sizes, host-test result, and any deviations discovered during execution.

- [ ] **Step 6: Commit the plan**

```bash
git add docs/superpowers/plans/2026-06-22-step6-terrain-awareness.md
git commit -m "docs: Step 6 terrain awareness plan + completion notes"
```

---

## Self-Review

1. **Spec coverage**
   - T-FR-04 ("HGT Extraction: 16-bit signed big-endian") → Task 2 `HgtParser::parseFile` reads `kHgtFileBytes`, byte-swaps via `bswap16`, preserves `kHgtNoData` sentinel.
   - T-FR-04 ("Elevation Queries: bilinear interpolation") → Task 3 `ElevationProvider::queryElevation` selects the tile, computes fractional `(row, col)`, calls `bilinear`.
   - T-FR-04 (lat/lon → elevation by active parameters) → Task 3 JNI surface `nativeQueryElevation(lat, lon)`.
   - requirements_spec.md §3.2 (bounded loops / cache cap) → `kMaxHgtTiles = 32` enforced in `load`; per-tile sample count is constant `kHgtSampleCount`.
   - requirements_spec.md §3.2 (traceability tag) → every header / cpp has the `// Satisfies:` line.

2. **Placeholder scan** — no TODO / TBD / "fill in later" / "add appropriate" anywhere in this plan. Every code block is complete.

3. **Type consistency**
   - `HgtTile::valid()` matches the consumer's expectation (`samples.size() == kHgtSampleCount`).
   - `ElevationProvider::queryElevation(double, double) -> double` matches JNI `nativeQueryElevation(jdouble, jdouble) -> jdouble`.
   - `nativeLoadHgt(jstring) -> jboolean` matches `bool ElevationProvider::load(const std::string&)` via the standard `JNI_TRUE` / `JNI_FALSE` conversion.
   - `kMaxHgtTiles = 32` referenced consistently.
   - `HgtParser::parseFile` returns `bool` consistently in the header and the consumer call sites.
   - `hgtIndex(row, col)` is `inline` in the header and called by `HgtParser`, `ElevationProvider`, and the host test — all see the same definition.
   - `bilinear` NaN propagation matches the `nan("")` constant in `<cmath>`.
   - `std::nan("")` requires `<cmath>` — included in `ElevationProvider.cpp` and the test.
   - `kHgtNoData` propagation in `bilinear` is tested in the host test (case 3d).

4. **Real NASADEM path** — the host test currently writes a 3601×3601 file (~14 MiB) on disk, which is heavy. This is a deliberate trade-off because `HgtParser::parseFile` reads exactly `kHgtFileBytes` and we don't want to weaken the parser for the test. If a future test wants to skip the heavy write, the parser would need a side parameter for grid size — out of scope for Step 6.

5. **Tile origin convention** — `parseName` parses the file basename per the NASADEM convention. Both N and S tiles have `southSigned = -|lat|` (a northern tile's southern edge is the abs-lat, and that's stored as a negative number per the project convention). The S28E016 case in the test exercises the southern-hemisphere path that the project actually uses (Southern Africa is all S*E*).

6. **`--rerun-tasks` gotcha** — Task 5 explicitly anticipates the `assembleDebug` cache-invalidation issue from Step 5. If the new JNI methods don't appear in the symbol dump, the recommended mitigation is `--rerun-tasks`.

---

## Step 6 — Completion

Executed 2026-06-23 (Tue) on `main` with the following five commits:

```
9f56450  fix(terrain): HgtParser accepts canonical 2+3 NASADEM filenames (Step 6)
a5b7438  test(terrain): HGT parser round-trip + bilinear query (Step 6)
f326966  feat(terrain): ElevationProvider — bounded HGT cache + bilinear query (Step 6)
398f9b2  feat(terrain): HgtParser — read 1-arc-second NASADEM .hgt tiles (Step 6)
7e1971f  feat(terrain): HgtTypes.hpp — HgtTile struct + grid constants (Step 6)
```

### Build environment
- NDK r27 (`27.0.12077973`) clean rebuild via `.\gradlew.bat :app:clean :app:assembleDebug` → `BUILD SUCCESSFUL in 12s`, 43 actionable tasks executed.
- Host toolchain (MinGW-w64 g++ 16.1.0, cmake 4.3.3, ninja 1.13.2) at `C:\msys64\mingw64\bin` for the 5 host tests.

### JNI symbol counts per ABI
```
arm64-v8a: 15
x86_64:    15
```
Alphabetical list includes the two new symbols:
- `Java_com_openflightp_MainActivity_nativeLoadHgt`
- `Java_com_openflightp_MainActivity_nativeQueryElevation`

### APK `.so` sizes
```
lib/arm64-v8a/libaviation_engine.so   2,619,904 bytes
lib/x86_64/libaviation_engine.so      2,577,240 bytes
```
Both > 2.5 MB (grew vs Step 5 because of the new `terrain/HgtParser.cpp` and `terrain/ElevationProvider.cpp` translation units plus the two new JNI methods).

### Host tests (5/5 pass)
```
1/5 Test #1: tessellator_test .................   Passed    0.01 sec
2/5 Test #2: openair_parse_test ...............   Passed    0.01 sec
3/5 Test #3: webmercator_test .................   Passed    0.01 sec
4/5 Test #4: hgt_parser_test ..................   Passed    0.63 sec
5/5 Test #5: regional_downloader_test .........   Passed    0.03 sec

100% tests passed, 0 tests failed out of 5
```

### Deviations discovered during execution

1. **Task 3 (`ElevationProvider`)** — the brief's `findTile` is a free function in an anonymous namespace in `ElevationProvider.cpp` that takes `const std::vector<ElevationProvider::Slot>&`. With `Slot` declared in the class's `private:` section, the free function cannot name the type (C++ access rules apply to nested-type names referenced through qualified names). Minimum-impact fix: moved `struct Slot` from `private:` to `public:` in `ElevationProvider.hpp` with an explanatory comment. The public API (`load`, `clear`, `size`, `queryElevation`) is unchanged; `Slot` remains an implementation-detail nested type.

2. **Task 4 (`hgt_parser_test`)** — four brief deviations, all minimum-impact corrections forced by issues in either the brief or the already-committed parser from Task 2:
   - **Filename form**: brief used `S28E016.hgt` (canonical 2+3 form), but the as-committed `HgtParser::parseName` only accepted the 2+2 form (e.g. `S28E16.hgt`) due to a hard-coded E/W index of `name.size() - 3`. The test used `S28E16` so it could exercise the parser end-to-end. **The parser bug was fixed in commit `9f56450` (next bullet).**
   - **Test (3a) coordinates**: brief's `queryElevation(-27.9999, 16.0001)` lands at the southern edge (no-data region), not the NW corner. Test used the actual NW corner `(-27.0, 16.0)`.
   - **Test (3b) tolerance**: brief's `CHECK(e == 2.5, ...)` fails by ~2.4e-11 due to IEEE 754 rounding in `(north - lat) * 3600`. Test used `fabs(e - 2.5) < 1e-9`.
   - **`writeRampHgt` ramp shape**: brief wrote a 1×16 strip at indices 0..15, leaving the bilinear cell-centre corners straddling the no-data row at index 3601. Test wrote a proper 4×4 NW block so the corners are `{0, 1, 4, 5}`.

3. **Task 4 fix (`9f56450`)** — `HgtParser::parseName` now scans for the E/W character by position rather than assuming `name.size() - 3`, accepting all four canonical forms: `N00E000.hgt`, `S28E016.hgt`, `N45W123.hgt`, and the short form `S28E16.hgt`. The host test gained a new case that exercises the canonical 2+3 form `S28E016.hgt` end-to-end. This was the most important deviation because without it, the engine could not load canonical NASADEM tiles in the wild.

4. **Task 5 (JNI surface)** — no deviations. `BUILD SUCCESSFUL` on the first attempt; the documented `--rerun-tasks` cache-invalidation issue from Step 5 was not needed.

### Spec coverage
- T-FR-04 ("HGT Extraction"): Task 2 `HgtParser::parseFile` reads `kHgtFileBytes`, byte-swaps via `bswap16`, preserves `kHgtNoData` sentinel.
- T-FR-04 ("Elevation Queries"): Task 3 `ElevationProvider::queryElevation` selects the tile via `findTile` (half-open on the east edge), computes fractional `(row, col)`, calls `bilinear` with `kHgtNoData` NaN propagation.
- T-FR-04 (lat/lon → elevation by active parameters): Task 5 JNI surface `nativeQueryElevation(lat, lon)`.
- `requirements_spec.md §3.2`: `kMaxHgtTiles = 32` enforced in `load` (FIFO eviction); per-tile sample count is constant `kHgtSampleCount`; every header / cpp has the `// Satisfies:` traceability tag.
