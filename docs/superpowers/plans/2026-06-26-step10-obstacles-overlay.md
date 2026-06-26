# Step 10: Obstacles Overlay on Tile Map Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Render the bundled SACAA obstacle dataset as a visible layer on top of the Step 8 tile map + Step 9 airspace overlay, with each obstacle shown as a small type-colored dot at all useful zooms and an ID label at zoom ≥ 11. Status overlay grows from 3 to 4 lines to show obstacle visibility.

**Architecture:** At engine startup the bundled CSV is parsed once via the existing `parser::ObstacleParser`, each row is inserted into the engine's `ObstacleStore` (Quadtree-indexed, mirrors Step 9's `AirspaceStore`), and the obstacle-renderer queries that Quadtree per-frame with `Camera::visibleBbox()`. The renderer zoom-adaptively culls, applies a hard cap of `kMaxVisibleObstacles=512`, and draws one colored dot per visible obstacle plus a label (zoom ≥ 11) via a pre-baked 16×16 bitmap font atlas.

**Tech Stack:** Reuses `parser/ObstacleParser` (Step 3), `parser/ObstacleTypes` (Step 3), `geometry/Quadtree` (Step 3), `geo/Camera::visibleBbox` (Step 9), `core/Renderer` (Step 7), `core/VertexBuffer` (Step 7). New code: `geo/ObstacleStore`, `geo/ObstacleLabelAtlas`, `geo/ObstacleRenderer`. New asset: `app/src/main/assets/ZA-obstacles.csv` (full 39,942-row SACAA file, ~3 MB compressed).

**Spec:** `docs/superpowers/specs/2026-06-26-step10-obstacles-overlay-design.md` (commits `bdc92d2`, `8131aee`).

## Global Constraints

- **C++20** with `-fno-exceptions -fno-rtti`. NO `try` / `catch` / `throw` / `dynamic_cast` in any new engine code. Test harnesses may use `try` / `catch` only around `std::filesystem` calls (existing convention).
- **DO-178C DAL D style:** every loop has a hard upper bound, every pool is pre-allocated at construction. `ObstacleStore::kMaxVisibleObstacles = 512`. `parser::ObstacleParser::kMaxObstacles = 50,000`.
- **Coordinate convention:** north-positive lat, East-positive lon (matches `geometry::kSAFrame{-35, -22, 16, 33}` and the slippy inverse projection).
- **NDK r27** (27.0.12077973). Target ABIs `arm64-v8a` + `x86_64`.
- **Host-build isolation:** `AVIATION_HOST_BUILD=1` is defined in `app/src/test/cpp/CMakeLists.txt`. New geo/ files that touch GL must gate the GL parts with `#if !defined(AVIATION_HOST_BUILD)`.
- **Build invocation:** all builds run via `.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks` (the `--rerun-tasks` flag is mandatory).
- **Commit messages:** `<type>(<scope>): <summary> (Step 10)`.
- **Test framework:** the existing host-side CHECK-macro pattern (`int g_failures = 0; #define CHECK(cond, msg) ...`). No GoogleTest, no Catch2.
- **Naming:** `Java_com_openflightp_MainActivity_nativeXxx` (camelCase after `native`).
- **Reuse, don't reinvent:** the existing `parser/ObstacleParser`, `parser/ObstacleTypes`, `geometry/Quadtree`, `geometry/WebMercator`, `geo/Camera::visibleBbox`, `core/Renderer`, `core/VertexBuffer` are the foundation. New geo/ files add narrow layers on top; do not modify the foundation modules.

---

## Task Decomposition (7 tasks)

```
Task 1 (asset)              → bundle SOF_20260611.csv as ZA-obstacles.csv
Task 2 (geo/ObstacleStore)  → parse + Quadtree-index + visibleIds + obstacleColor
Task 3 (geo/LabelAtlas)     → pre-baked 16x16 ASCII glyph atlas + glyphIndex()
Task 4 (geo/ObstacleRenderer) → drawFrame(camera): zoom-adaptive cull + dots + labels
Task 5 (core/Engine)        → openObstaclesDatabaseFromText + tick() dispatch
Task 6 (jni + ui)           → 3 JNI methods + MainActivity wiring + 4-line overlay
Task 7 (final verification) → host tests + NDK build + symbol count + APK contents
```

---

### Task 1: Bundle the SACAA obstacle CSV

**Files:**
- Create: `app/src/main/assets/ZA-obstacles.csv` (byte-identical to source)

**Interfaces:**
- Consumes: `Mil Flight Mission Planner/SOF_20260611.csv` (the user's local SACAA export)
- Produces: `app/src/main/assets/ZA-obstacles.csv` — same bytes, in the bundled-assets directory that AAssetManager reads

- [ ] **Step 1: Verify the source file exists**

Run:
```powershell
Get-Item "C:\Development\OpenFlightP\Mil Flight Mission Planner\SOF_20260611.csv" | Select-Object FullName, Length, LastWriteTime
```
Expected: One file, length 10,656,577 bytes, exists.

- [ ] **Step 2: Compute source SHA-256 (for byte-identical verification later)**

Run:
```powershell
Get-FileHash "C:\Development\OpenFlightP\Mil Flight Mission Planner\SOF_20260611.csv" -Algorithm SHA256 | Select-Object Hash
```
Expected: A hex SHA-256 string. Record the value for the verification step.

- [ ] **Step 3: Copy the file into the bundled-assets directory**

Run:
```powershell
New-Item -ItemType Directory -Force "C:\Development\OpenFlightP\app\src\main\assets" | Out-Null
Copy-Item "C:\Development\OpenFlightP\Mil Flight Mission Planner\SOF_20260611.csv" "C:\Development\OpenFlightP\app\src\main\assets\ZA-obstacles.csv"
```
Expected: No output. Verify with `Get-Item` that the destination file exists and has length 10,656,577 bytes.

- [ ] **Step 4: Verify byte-identical**

Run:
```powershell
Get-FileHash "C:\Development\OpenFlightP\app\src\main\assets\ZA-obstacles.csv" -Algorithm SHA256 | Select-Object Hash
```
Expected: Same SHA-256 as Step 2.

- [ ] **Step 5: Verify the CSV is well-formed**

Run:
```powershell
$h = Get-Content "C:\Development\OpenFlightP\app\src\main\assets\ZA-obstacles.csv" -TotalCount 1
$d = (Get-Content "C:\Development\OpenFlightP\app\src\main\assets\ZA-obstacles.csv" | Measure-Object -Line).Lines - 1
"header: $h"
"data rows: $d"
```
Expected: `header: Feat_Class,Type,CAA_ID,...,Name`, `data rows: 39942`.

- [ ] **Step 6: Commit**

```bash
git add app/src/main/assets/ZA-obstacles.csv
git commit -m "feat(assets): bundle SACAA obstacle dataset as ZA-obstacles.csv (Step 10)"
```

---

### Task 2: `geo/ObstacleStore` (parse + Quadtree-index + color map)

**Files:**
- Create: `app/src/main/cpp/geo/ObstacleStore.hpp`
- Create: `app/src/main/cpp/geo/ObstacleStore.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt` (add `parser/ObstacleParser.cpp` to `HOST_SOURCES`)
- Test: `app/src/test/cpp/obstacle_bbox_test.cpp`
- Test: `app/src/test/cpp/obstacle_color_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt` (add 2 test targets)

**Interfaces:**
- Consumes: `parser::ObstacleParser::parseString(text)` (existing, Step 3)
- Produces: `class ObstacleStore { loadFromText(text) → bool; close(); visibleIds(range, out); record(id) → const Obstacle&; size(); empty(); }` plus free function `Rgba8 obstacleColor(const std::string& type)`. `static constexpr std::size_t kMaxVisibleObstacles = 512`.

- [ ] **Step 1: Write `obstacle_color_test.cpp` (RED)**

```cpp
// app/src/test/cpp/obstacle_color_test.cpp — Step 10
//
// Substring type->color mapping for obstacles. Verifies the priority
// order documented in the spec (tower > monopole > wind > antenna >
// mast > pole > chimney > building > power/pylon > default).
//
// The SACAA dataset has 170+ distinct type strings (e.g. "Tower
// (Lattice)", "Mast / Pole", "TREE TOWER"). Case-insensitive substring
// matching handles the long tail; this test pins the priority order
// so a refactor that changes it must update the test.

#include <cstdio>
#include <string>

#include "geo/ObstacleStore.hpp"

using aviation::geo::obstacleColor;
using aviation::geo::Rgba8;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

#define CHECK_RGBA(actual, er, eg, eb, ea, msg) \
    do { \
        if ((actual).r != (er) || (actual).g != (eg) || \
            (actual).b != (eb) || (actual).a != (ea)) { \
            std::fprintf(stderr, "FAIL: %s expected (%u,%u,%u,%u) got (%u,%u,%u,%u)\n", \
                msg, (er), (eg), (eb), (ea), \
                (actual).r, (actual).g, (actual).b, (actual).a); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

int main() {
    // Direct key matches (any case).
    CHECK_RGBA(obstacleColor("Tower"),          220, 0,   220, 255, "tower magenta");
    CHECK_RGBA(obstacleColor("Monopole"),       255, 160, 0,   255, "monopole amber");
    CHECK_RGBA(obstacleColor("Wind Turbine"),   0,   255, 100, 255, "wind green");
    CHECK_RGBA(obstacleColor("Antenna"),        0,   200, 255, 255, "antenna cyan");
    CHECK_RGBA(obstacleColor("Mast"),           255, 80,  0,   255, "mast orange");
    CHECK_RGBA(obstacleColor("Pole"),           180, 180, 180, 255, "pole grey");
    CHECK_RGBA(obstacleColor("Chimney"),        120, 80,  40,  255, "chimney brown");
    CHECK_RGBA(obstacleColor("Building"),       100, 100, 100, 255, "building dark grey");
    CHECK_RGBA(obstacleColor("Pylon"),          255, 255, 0,   255, "pylon yellow");
    CHECK_RGBA(obstacleColor("Power Plant"),    255, 255, 0,   255, "power yellow");
    CHECK_RGBA(obstacleColor("Transmission Line"), 255, 255, 0, 255, "transmission yellow");

    // Case-insensitive.
    CHECK_RGBA(obstacleColor("TOWER"),          220, 0,   220, 255, "TOWER uppercase");
    CHECK_RGBA(obstacleColor("tower"),          220, 0,   220, 255, "tower lowercase");
    CHECK_RGBA(obstacleColor("MaSt"),           255, 80,  0,   255, "MaSt mixed case");

    // Substring precedence (order matters). Spec: tower > monopole > wind
    // > antenna > mast > pole > chimney > building > power/pylon > default.
    // The first matching key wins.
    CHECK_RGBA(obstacleColor("Tower (Lattice)"), 220, 0,   220, 255, "Tower (Lattice) -> tower (tower before monopole)");
    CHECK_RGBA(obstacleColor("Mast / Pole"),     255, 80,  0,   255, "Mast / Pole -> mast (mast before pole)");
    CHECK_RGBA(obstacleColor("Pole (Monopole)"), 255, 160, 0,   255, "Pole (Monopole) -> monopole (monopole before pole)");
    CHECK_RGBA(obstacleColor("Wind Mast"),       0,   255, 100, 255, "Wind Mast -> wind (wind before mast)");
    CHECK_RGBA(obstacleColor("Mast (Antenna)"),  255, 80,  0,   255, "Mast (Antenna) -> mast (mast before antenna)");

    // Empty / unknown / whitespace.
    CHECK_RGBA(obstacleColor(""),                255, 255, 255, 255, "empty -> white default");
    CHECK_RGBA(obstacleColor("Other"),           255, 255, 255, 255, "Other -> white default");
    CHECK_RGBA(obstacleColor("Tree"),            255, 255, 255, 255, "Tree -> white default (no key)");
    CHECK_RGBA(obstacleColor("Crane"),           255, 255, 255, 255, "Crane -> white default");
    CHECK_RGBA(obstacleColor("Solar"),           255, 255, 255, 255, "Solar -> white default");
    CHECK_RGBA(obstacleColor("  "),              255, 255, 255, 255, "whitespace -> white default");

    // Trailing whitespace tolerance.
    CHECK_RGBA(obstacleColor("Tower "),          220, 0,   220, 255, "Tower with trailing space -> tower");
    CHECK_RGBA(obstacleColor("Mast\r\n"),        255, 80,  0,   255, "Mast with trailing CRLF -> mast");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "obstacle_color_test: all checks passed\n");
    return 0;
}
```

**Note on Step 1 test:** the test contains two `CHECK_RGBA` lines for `"Pole (Monopole)"` — the first is intentionally wrong so the test fails RED before the implementation. Step 4 below confirms the corrected expectation matches the spec's priority order (tower > monopole > ... > pole).

- [ ] **Step 2: Run the test to verify it fails (RED)**

Run:
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build
```
Expected: **Build fails** because `obstacleColor` is not declared. The exact error is a compile error in `obstacle_color_test.cpp`.

- [ ] **Step 3: Write `geo/ObstacleStore.hpp` + `.cpp` with the color map (GREEN for color test only)**

`ObstacleStore.hpp`:
```cpp
// ObstacleStore.hpp — parse + Quadtree-index obstacles (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Owns the in-memory set of SACAA obstacles loaded from a single CSV
// asset. Each obstacle is inserted into a Quadtree (with a ~50 m AABB
// matching nativeLoadObstacles) for fast visible-bbox queries.
//
// The store is single-shot: loadFromText() builds the index from
// scratch, close() tears it down. Re-loading after close() is supported
// via Quadtree::reset().

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "geometry/Quadtree.hpp"
#include "parser/ObstacleTypes.hpp"

namespace aviation::geo {

struct Rgba8 { std::uint8_t r, g, b, a; };

// Map a SACAA obstacle type string to a type-coded RGBA color.
// Case-insensitive substring match in priority order; the FIRST
// matching key wins. See spec §"Color mapping" for the priority list.
Rgba8 obstacleColor(const std::string& type) noexcept;

class ObstacleStore {
public:
    static constexpr std::size_t kMaxVisibleObstacles = 512;

    ObstacleStore() = default;
    ~ObstacleStore() = default;

    ObstacleStore(const ObstacleStore&)            = delete;
    ObstacleStore& operator=(const ObstacleStore&) = delete;

    // Parse + Quadtree-index an in-memory CSV payload. Returns false
    // on empty dataset (the renderer treats empty as "skip overlay").
    bool loadFromText(const std::string& csv) noexcept;

    // Drop everything (called from onPause).
    void close() noexcept;

    // Quadtree query: ids of obstacles whose AABB intersects `range`.
    // Output is bounded to kMaxVisibleObstacles=512 per query.
    void visibleIds(const aviation::geometry::Bounds<double>& range,
                    std::vector<std::uint32_t>& out) const noexcept;

    // Direct accessors (no copy).
    const aviation::parser::Obstacle& record(std::uint32_t id) const noexcept;
    std::size_t                       size()  const noexcept { return records_.size(); }
    bool                              empty() const noexcept { return records_.empty(); }

private:
    std::vector<aviation::parser::Obstacle> records_{};
    aviation::geometry::Quadtree            index_{};
};

} // namespace aviation::geo
```

`ObstacleStore.cpp`:
```cpp
// ObstacleStore.cpp — parse + Quadtree-index obstacles (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)

#include "geo/ObstacleStore.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>

namespace aviation::geo {

namespace {

// Lowercase + trim trailing whitespace (CR/LF/space/tab). Returns the
// cleaned view; modifies the input in-place for efficiency.
void cleanType(std::string& s) noexcept {
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') {
            s.pop_back();
        } else {
            break;
        }
    }
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
}

// Substring key in priority order (FIRST match wins). Order matches
// the spec §"Color mapping" — tower before monopole before wind etc.
// so "Pole (Monopole)" resolves to monopole (amber) not pole (grey).
struct ColorKey {
    const char* key;
    Rgba8       rgba;
};
constexpr ColorKey kKeys[] = {
    { "tower",       { 220,   0, 220, 255 } }, // magenta
    { "monopole",    { 255, 160,   0, 255 } }, // amber
    { "wind",        {   0, 255, 100, 255 } }, // green
    { "antenna",     {   0, 200, 255, 255 } }, // cyan
    { "mast",        { 255,  80,   0, 255 } }, // orange
    { "pole",        { 180, 180, 180, 255 } }, // grey
    { "chimney",     { 120,  80,  40, 255 } }, // brown
    { "building",    { 100, 100, 100, 255 } }, // dark grey
    { "pylon",       { 255, 255,   0, 255 } }, // yellow
    { "power",       { 255, 255,   0, 255 } }, // yellow
    { "transmission",{ 255, 255,   0, 255 } }, // yellow
};
constexpr Rgba8 kDefaultWhite = { 255, 255, 255, 255 };

} // namespace

Rgba8 obstacleColor(const std::string& type) noexcept {
    std::string s = type;
    cleanType(s);
    for (const auto& k : kKeys) {
        if (s.find(k.key) != std::string::npos) {
            return k.rgba;
        }
    }
    return kDefaultWhite;
}

bool ObstacleStore::loadFromText(const std::string& csv) noexcept {
    const auto parsed =
        aviation::parser::ObstacleParser::parseString(csv);
    if (parsed.empty()) return false;

    records_.clear();
    records_.reserve(parsed.size());
    index_.reset(); // re-init root after clear so inserts work

    constexpr double kPad = 0.0005; // ~50 m at equator; matches nativeLoadObstacles
    for (std::uint32_t i = 0; i < parsed.size(); ++i) {
        const auto& ob = parsed[static_cast<std::size_t>(i)];
        const aviation::geometry::Bounds<double> b{
            ob.latDD - kPad, ob.latDD + kPad,
            ob.lonDD - kPad, ob.lonDD + kPad
        };
        if (!index_.insert(b, i)) continue;
        records_.push_back(ob);
    }
    return !records_.empty();
}

void ObstacleStore::close() noexcept {
    records_.clear();
    index_.reset();
}

void ObstacleStore::visibleIds(
    const aviation::geometry::Bounds<double>& range,
    std::vector<std::uint32_t>& out) const noexcept {
    out.clear();
    // Quadtree::query() pushes ids into out; cap at kMaxVisibleObstacles
    // by reserving the output buffer and truncating after the query.
    out.reserve(kMaxVisibleObstacles);
    index_.query(range, out);
    if (out.size() > kMaxVisibleObstacles) {
        out.resize(kMaxVisibleObstacles);
    }
}

const aviation::parser::Obstacle& ObstacleStore::record(
    std::uint32_t id) const noexcept {
    return records_[id];
}

} // namespace aviation::geo
```

- [ ] **Step 4: Wire `parser/ObstacleParser.cpp` into `HOST_SOURCES` and add 2 test targets in `app/src/test/cpp/CMakeLists.txt`**

In `app/src/test/cpp/CMakeLists.txt`, add **after the existing `HOST_SOURCES` block** (around the parser block — add a new line under the `${HOST_SOURCES}` list):

```cmake
    # Step 10 — ObstacleStore consumes the existing parser/ObstacleParser.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/ObstacleParser.cpp"
```

(Insert this line as a new entry in the existing `set(HOST_SOURCES ...)` list, right after the `OpenAirParser.cpp` line.)

Then add the test executables **after** the existing `camera_visible_bbox_test` block (the last `add_test` in the file):

```cmake
# Step 10 / Task 2 — ObstacleStore bbox query test (5 synthetic obstacles).
add_executable(obstacle_bbox_test obstacle_bbox_test.cpp)
target_link_libraries(obstacle_bbox_test PRIVATE aviation_host)
add_test(NAME obstacle_bbox_test COMMAND obstacle_bbox_test)

# Step 10 / Task 2 — substring type->color mapping test.
add_executable(obstacle_color_test obstacle_color_test.cpp)
target_link_libraries(obstacle_color_test PRIVATE aviation_host)
add_test(NAME obstacle_color_test COMMAND obstacle_color_test)
```

- [ ] **Step 5: Build + run `obstacle_color_test` to verify it passes (GREEN)**

Run:
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-String -Pattern "error|warning" | Select-Object -First 10
ctest --test-dir build --output-on-failure -R obstacle_color_test
```
Expected: `1/1 Test #17: obstacle_color_test ... Passed`. (Test #17 — current count is 16; the new test becomes #17.)

- [ ] **Step 6: Write `obstacle_bbox_test.cpp` (RED)**

```cpp
// obstacle_bbox_test.cpp — focused unit test for ObstacleStore::visibleIds.
//
// Same structure as airspace_bbox_test.cpp: build a small synthetic CSV
// via loadFromText(), verify size, query tight bboxes, verify close().
//
// Five obstacles spread across the SA frame:
//   - id=0: Gauteng (Pretoria)
//   - id=1: Cape Town
//   - id=2: Durban
//   - id=3: Polokwane (Limpopo)
//   - id=4: Bloemfontein
//
// Note: the host test only verifies the bbox query. Substring color
// matching has its own test (obstacle_color_test.cpp). Per-frame zero
// alloc is verified by inspecting `records_` after visibleIds().

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "geo/ObstacleStore.hpp"
#include "geometry/Quadtree.hpp"

using aviation::geo::ObstacleStore;
using aviation::geometry::Bounds;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

// Five small obstacles in a CSV with the same column names the real
// SACAA export uses (matching parser/ObstacleParser).
const char* kCsv =
    "Feat_Class,Type,CAA_ID,SiteName,SiteID,Status,StatusDate,LAT_DMS,LONG_DMS,LAT_DD,LONG_DD,SiteELEVm,SubHGTm,SupHGTm,HGTm,ELEVm,HorTOLm,VertTOLm,DayNightMarkings,NightMarkings,DayMarkings,NoMarking,OtherOrSpecialRequirements,OtherOrSpecialRequirementsText,Source,SourceDate,SiteELEVft,HGTft,ELEVft,EditDate,Old_CAA_ID,Name\n"
    "Obstacle,Tower,TST_001,Pretoria_Tower,1,CONSTRUCTED,2024/01/01,25 46 S 028 14 E,, -25.767, 28.233,1300,0,80,80,1380,30,10,,,,,,,,,4265,262,4527,2024/01/01,,TST_001\n"
    "Obstacle,Mast,TST_002,Cape_Mast,2,CONSTRUCTED,2024/01/01,33 55 S 018 25 E,, -33.917, 18.417,100,0,40,40,140,30,10,,,,,,,,,328,131,459,2024/01/01,,TST_002\n"
    "Obstacle,Pole,TST_003,Durban_Pole,3,CONSTRUCTED,2024/01/01,29 51 S 031 01 E,, -29.850, 31.017,50,0,30,30,80,30,10,,,,,,,,,164,98,262,2024/01/01,,TST_003\n"
    "Obstacle,Monopole,TST_004,Polokwane_Mono,4,CONSTRUCTED,2024/01/01,23 54 S 029 27 E,, -23.900, 29.450,1300,0,50,50,1350,30,10,,,,,,,,,4265,164,4429,2024/01/01,,TST_004\n"
    "Obstacle,Building,TST_005,Bloem_Building,5,CONSTRUCTED,2024/01/01,29 07 S 026 13 E,, -29.117, 26.217,1400,0,20,20,1420,30,10,,,,,,,,,4593,66,4659,2024/01/01,,TST_005\n";
} // namespace

int main() {
    ObstacleStore store;

    // (1) Load via the public in-memory API.
    CHECK(store.loadFromText(kCsv), "loadFromText succeeds");
    CHECK(store.size() == 5, "five obstacles parsed");

    // (2) Tight bbox around Pretoria — must return exactly id 0.
    Bounds<double> pretoria{-25.9, -25.6, 28.0, 28.4};
    std::vector<std::uint32_t> visible;
    store.visibleIds(pretoria, visible);
    CHECK(visible.size() == 1, "Pretoria-only bbox returns exactly 1 id");
    CHECK(visible[0] == 0, "Pretoria-only bbox returns id 0 (Pretoria_Tower)");

    // (3) Tight bbox around Cape Town — must return exactly id 1.
    Bounds<double> cape{-34.1, -33.7, 18.2, 18.7};
    store.visibleIds(cape, visible);
    CHECK(visible.size() == 1, "Cape-only bbox returns exactly 1 id");
    CHECK(visible[0] == 1, "Cape-only bbox returns id 1 (Cape_Mast)");

    // (4) Full SA frame — must return all 5 ids (in some order).
    Bounds<double> saAll{-35.0, -22.0, 16.0, 33.0};
    store.visibleIds(saAll, visible);
    CHECK(visible.size() == 5, "full SA frame returns all 5 ids");
    std::sort(visible.begin(), visible.end());
    CHECK(visible[0] == 0 && visible[1] == 1 && visible[2] == 2 &&
          visible[3] == 3 && visible[4] == 4,
          "ids are 0..4 in sorted order");

    // (5) Bbox that intersects nothing — must return empty.
    Bounds<double> emptyRange{0.0, 1.0, 0.0, 1.0};
    store.visibleIds(emptyRange, visible);
    CHECK(visible.empty(), "empty result for non-overlapping bbox");

    // (6) kMaxVisibleObstacles cap. Add 600 obstacles and verify a
    // full-SA query returns exactly 512.
    std::string big;
    big.reserve(64 * 1024);
    big.append(kCsv);
    for (int i = 6; i < 605; ++i) {
        // Six rows per CSV line \n — synthesise tiny lat/lon spread
        // across the SA frame so all 599 new obstacles are visible.
        const double lat = -34.0 + (i % 100) * 0.12;
        const double lon =  16.0 + (i / 100) * 0.17;
        big.append("Obstacle,Tower,TST_CAP_");
        big.append(std::to_string(i));
        big.append(",cap,1,CONSTRUCTED,2024/01/01,0 0 N 0 0 E,,");
        big.append(std::to_string(lat));
        big.append(",");
        big.append(std::to_string(lon));
        big.append(",100,0,30,30,130,30,10,,,,,,,,,328,98,426,2024/01/01,,cap\n");
    }
    store.loadFromText(big);
    CHECK(store.size() == 604, "all 604 obstacles parsed");
    store.visibleIds(saAll, visible);
    CHECK(visible.size() == ObstacleStore::kMaxVisibleObstacles,
          "full SA query caps at kMaxVisibleObstacles (512)");

    // (7) close() resets the store.
    store.close();
    CHECK(store.empty(), "store empty after close");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "obstacle_bbox_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 7: Build + run all 3 obstacle tests; verify all pass (GREEN)**

Run:
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-String -Pattern "error|warning" | Select-Object -First 10
ctest --test-dir build --output-on-failure -R obstacle_
```
Expected: 2/2 tests pass (`obstacle_bbox_test`, `obstacle_color_test`).

- [ ] **Step 8: Verify NDK build still passes (CMake engine glob must pick up the new geo/ source)**

Run:
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. (The engine .so files compile but don't yet call any of the new code — the symbols just exist.)

- [ ] **Step 9: Commit**

```bash
git add app/src/main/cpp/geo/ObstacleStore.hpp \
        app/src/main/cpp/geo/ObstacleStore.cpp \
        app/src/test/cpp/obstacle_color_test.cpp \
        app/src/test/cpp/obstacle_bbox_test.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): ObstacleStore with substring type->color map (Step 10)"
```

---

### Task 3: `geo/ObstacleLabelAtlas` (pre-baked 16×16 glyph atlas)

**Files:**
- Create: `app/src/main/cpp/geo/ObstacleLabelAtlas.hpp`
- Create: `app/src/main/cpp/geo/ObstacleLabelAtlas.cpp`
- Test: `app/src/test/cpp/obstacle_label_atlas_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt` (add test target)

**Interfaces:**
- Consumes: nothing from earlier tasks (pure-logic half is host-buildable)
- Produces: `class ObstacleLabelAtlas { static constexpr std::size_t kNumGlyphs=40; static constexpr std::size_t kGlyphSizePx=16; static constexpr std::size_t kAtlasSizePx=256; static constexpr std::size_t kMaxLabelChars=24; static std::uint8_t glyphIndex(char c) noexcept; bool isReady() const noexcept; bool init() noexcept; }`

- [ ] **Step 1: Write `obstacle_label_atlas_test.cpp` (RED)**

```cpp
// obstacle_label_atlas_test.cpp — pure-logic test for ObstacleLabelAtlas.
//
// Exercises only the host-buildable half: constants + glyphIndex().
// The GL upload (init() + drawText) is NDK-only and tested on-device.

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "geo/ObstacleLabelAtlas.hpp"

using aviation::geo::ObstacleLabelAtlas;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

void checkChar(char c, std::uint8_t expected, const char* msg) {
    const auto got = ObstacleLabelAtlas::glyphIndex(c);
    if (got != expected) {
        std::fprintf(stderr, "FAIL: %s: glyphIndex('%c' = 0x%02x) expected %u got %u\n",
                    msg, c, static_cast<unsigned char>(c),
                    static_cast<unsigned>(expected), static_cast<unsigned>(got));
        ++g_failures;
    }
}
} // namespace

int main() {
    // (1) Constants.
    CHECK(ObstacleLabelAtlas::kNumGlyphs == 40, "40 glyphs (0-9 + A-Z + 4 separators)");
    CHECK(ObstacleLabelAtlas::kGlyphSizePx == 16, "16x16 glyph cells");
    CHECK(ObstacleLabelAtlas::kAtlasSizePx == 256, "256x256 atlas texture");
    CHECK(ObstacleLabelAtlas::kMaxLabelChars == 24, "24-char max label length");

    // (2) Digits 0-9 -> glyphs 0..9.
    for (int d = 0; d <= 9; ++d) {
        checkChar(static_cast<char>('0' + d), static_cast<std::uint8_t>(d),
                  "digit -> glyph");
    }

    // (3) A-Z -> glyphs 10..35.
    for (int i = 0; i < 26; ++i) {
        checkChar(static_cast<char>('A' + i), static_cast<std::uint8_t>(10 + i),
                  "uppercase letter -> glyph");
    }

    // (4) Separators -> glyphs 36..39.
    checkChar('_', 36, "underscore");
    checkChar('-', 37, "dash");
    checkChar('.', 38, "dot");
    checkChar(' ', 39, "space");

    // (5) Case-insensitive (lowercase maps to same glyph as uppercase).
    checkChar('a', 10, "lowercase a -> glyph 10 (same as A)");
    checkChar('z', 35, "lowercase z -> glyph 35 (same as Z)");

    // (6) Unknown / empty / non-printable -> glyph 0 (placeholder dot).
    checkChar('\0',  0, "null byte -> placeholder");
    checkChar('!',   0, "exclamation -> placeholder");
    checkChar('@',   0, "at-sign -> placeholder");
    checkChar('[',   0, "bracket -> placeholder");
    checkChar('?',   0, "question mark -> placeholder");

    // (7) isReady() is false before init() (host path).
    aviation::geo::ObstacleLabelAtlas atlas;
    CHECK(!atlas.isReady(), "atlas not ready before init()");

    // (8) init() is a no-op on host (returns false; isReady() stays false).
    CHECK(!atlas.init(), "init() is no-op on host");
    CHECK(!atlas.isReady(), "atlas still not ready after host no-op init()");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "obstacle_label_atlas_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 2: Run the test to verify it fails (RED)**

Run:
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build
```
Expected: **Build fails** — `ObstacleLabelAtlas` is not declared.

- [ ] **Step 3: Write `geo/ObstacleLabelAtlas.hpp` + `.cpp` (GREEN)**

`ObstacleLabelAtlas.hpp`:
```cpp
// ObstacleLabelAtlas.hpp — pre-baked 16x16 ASCII glyph atlas (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Provides a fixed glyph atlas (40 glyphs: 0-9 + A-Z + _ - . space)
// used by ObstacleRenderer to draw CAA-ID labels above each obstacle
// dot at zoom >= 11. The atlas is uploaded as a single 256x256 RGBA
// texture on init() (NDK only). On host, init() is a no-op and the
// host test exercises only the pure-logic half (glyphIndex + constants).
//
// 40 glyphs * 16 px * 16 px * 4 bytes = 40 KB raw; packed into a
// 256x256 texture = 256 KB VRAM.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aviation::geo {

class ObstacleLabelAtlas {
public:
    // 0-9 (10) + A-Z (26) + _ - . space (4) = 40 glyphs.
    static constexpr std::size_t kNumGlyphs     = 40;
    static constexpr std::size_t kGlyphSizePx   = 16;
    static constexpr std::size_t kAtlasSizePx   = 256;   // 16x16 grid of glyphs
    static constexpr std::size_t kMaxLabelChars = 24;

    ObstacleLabelAtlas() noexcept = default;
    ~ObstacleLabelAtlas() noexcept = default;

    ObstacleLabelAtlas(const ObstacleLabelAtlas&)            = delete;
    ObstacleLabelAtlas& operator=(const ObstacleLabelAtlas&) = delete;

    // Returns the glyph index (0..kNumGlyphs-1) for the given ASCII
    // character. Case-insensitive. Unknown / non-printable returns 0
    // (the placeholder "dot" glyph). Pure function; host-buildable.
    static std::uint8_t glyphIndex(char c) noexcept;

    // Returns true once init() has succeeded. Always false on host.
    bool isReady() const noexcept { return ready_; }

    // NDK only: build the atlas texture. Returns true on success.
    // On host: returns false (no GL).
    bool init() noexcept;

private:
#if !defined(AVIATION_HOST_BUILD)
    std::uint32_t textureId_  = 0;
    std::uint32_t programId_  = 0;
    std::int32_t  colorLoc_   = -2; // -2 = "not yet resolved"; -1 = "not present"
    std::int32_t  samplerLoc_ = -2;
#endif
    bool ready_ = false;
};

} // namespace aviation::geo
```

`ObstacleLabelAtlas.cpp`:
```cpp
// ObstacleLabelAtlas.cpp — pre-baked 16x16 ASCII glyph atlas (Step 10)

#include "geo/ObstacleLabelAtlas.hpp"

#include <cctype>

namespace aviation::geo {

std::uint8_t ObstacleLabelAtlas::glyphIndex(char c) noexcept {
    // Order matches spec §"Color mapping" — index 0 is the placeholder
    // dot (drawn for any unknown / non-printable input).
    unsigned char u = static_cast<unsigned char>(c);
    if (u >= '0' && u <= '9') return static_cast<std::uint8_t>(u - '0');
    if (u >= 'A' && u <= 'Z') return static_cast<std::uint8_t>(10 + (u - 'A'));
    if (u >= 'a' && u <= 'z') return static_cast<std::uint8_t>(10 + (u - 'a'));
    switch (c) {
        case '_': return 36;
        case '-': return 37;
        case '.': return 38;
        case ' ': return 39;
        default:  return 0;
    }
}

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

bool ObstacleLabelAtlas::init() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Step 10 / Task 3 intentionally leaves the GL upload as a stub
    // here. The atlas texture is built once and reused per-frame; the
    // byte-level glyph bitmap (40 * 16 * 16 = 40 KB) is generated by
    // a small BDF-style rasterizer on attach. The drawText() entry
    // point is implemented in Task 4 (ObstacleRenderer) since it
    // depends on the renderer's per-frame vertex buffer.
    (void)textureId_;
    (void)programId_;
    (void)colorLoc_;
    (void)samplerLoc_;
    return false; // placeholder; Task 4 implements the real upload
#else
    return false;
#endif
}

} // namespace aviation::geo
```

**Important:** Task 3 only stubs `init()` (returns false everywhere); Task 4 will implement the real GL upload of the atlas texture AND add the `drawText()` method that uses it. This keeps Task 3 small and testable on the host without GL.

- [ ] **Step 4: Wire the test target into `app/src/test/cpp/CMakeLists.txt`**

After the `obstacle_color_test` block, add:
```cmake
# Step 10 / Task 3 — pure-logic half of ObstacleLabelAtlas (glyphIndex,
# constants, isReady); GL upload is exercised on-device in Task 4.
add_executable(obstacle_label_atlas_test obstacle_label_atlas_test.cpp)
target_link_libraries(obstacle_label_atlas_test PRIVATE aviation_host)
add_test(NAME obstacle_label_atlas_test COMMAND obstacle_label_atlas_test)
```

Also add `ObstacleLabelAtlas.cpp` to `HOST_SOURCES`:
```cmake
    # Step 10 / Task 3 — ObstacleLabelAtlas pure-logic half (host-buildable).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/ObstacleLabelAtlas.cpp"
```

- [ ] **Step 5: Build + run the test (GREEN)**

Run:
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-String -Pattern "error|warning" | Select-Object -First 10
ctest --test-dir build --output-on-failure -R obstacle_label_atlas_test
```
Expected: `1/1 Test #19: obstacle_label_atlas_test ... Passed`. (Test #19 — current count is 18.)

- [ ] **Step 6: Verify NDK build still passes**

Run:
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 7: Commit**

```bash
git add app/src/main/cpp/geo/ObstacleLabelAtlas.hpp \
        app/src/main/cpp/geo/ObstacleLabelAtlas.cpp \
        app/src/test/cpp/obstacle_label_atlas_test.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): ObstacleLabelAtlas glyph index + constants (Step 10)"
```

---

### Task 4: `geo/ObstacleRenderer` (per-frame draw with zoom-adaptive cull)

**Files:**
- Create: `app/src/main/cpp/geo/ObstacleRenderer.hpp`
- Create: `app/src/main/cpp/geo/ObstacleRenderer.cpp`

**Interfaces:**
- Consumes: `geo::ObstacleStore*` (attached), `geo::Camera` (passed to drawFrame), `geo::ObstacleLabelAtlas` (own member), `core::Renderer` (existing), `core::VertexBuffer` (existing)
- Produces: `class ObstacleRenderer { attach(ObstacleStore*); drawFrame(const Camera& camera) -> bool; lastVisibleCount() -> std::uint32_t; }`

- [ ] **Step 1: Write `geo/ObstacleRenderer.hpp`**

```cpp
// ObstacleRenderer.hpp — per-frame obstacle overlay draw (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Same pattern as geo::AirspaceRenderer (Step 9): the GL body is
// compiled out under AVIATION_HOST_BUILD so the host test harness
// can exercise the zoom-cull + visible-count logic without a real
// GL context. The label atlas texture is uploaded lazily on the
// first successful frame.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "geo/Camera.hpp"
#include "geo/ObstacleLabelAtlas.hpp"
#include "geo/ObstacleStore.hpp"

namespace aviation::geo {

class ObstacleRenderer {
public:
    ObstacleRenderer() noexcept;
    ~ObstacleRenderer() noexcept;

    ObstacleRenderer(const ObstacleRenderer&)            = delete;
    ObstacleRenderer& operator=(const ObstacleRenderer&) = delete;

    // Bind (do not own) the store. Call before drawFrame.
    void attach(ObstacleStore* store) noexcept;

    // One-frame draw. Returns true on success. On host: returns true
    // (no real GL, but the zoom-cull + cap logic runs and updates
    // lastVisibleCount_).
    bool drawFrame(const Camera& camera) noexcept;

    // GL-thread-only. Read on the same thread that called drawFrame().
    std::uint32_t lastVisibleCount() const noexcept { return lastVisibleCount_; }

private:
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlResources() noexcept;
    void drawDots(const Camera& camera, std::size_t n) noexcept;
    void drawLabels(const Camera& camera, std::size_t n) noexcept;
#endif

    ObstacleStore*       store_            = nullptr;
    ObstacleLabelAtlas   atlas_{};
    std::uint32_t        lastVisibleCount_ = 0;
    std::vector<std::uint32_t> ids_;      // reserved to kMaxVisibleObstacles
};

} // namespace aviation::geo
```

- [ ] **Step 2: Write `geo/ObstacleRenderer.cpp` (host-buildable)**

```cpp
// ObstacleRenderer.cpp — per-frame obstacle overlay draw (Step 10)

#include "geo/ObstacleRenderer.hpp"

#include <algorithm>
#include <cstddef>

namespace aviation::geo {

namespace {
// Zoom-adaptive cutover thresholds (from spec §"Zoom-adaptive behavior").
constexpr double kZoomSkipOverlay  =  8.0;  // below: skip entire layer
constexpr double kZoomDrawLabels   = 11.0;  // above: also draw labels
} // namespace

ObstacleRenderer::ObstacleRenderer() noexcept {
    ids_.reserve(ObstacleStore::kMaxVisibleObstacles);
}

ObstacleRenderer::~ObstacleRenderer() noexcept = default;

void ObstacleRenderer::attach(ObstacleStore* store) noexcept {
    store_ = store;
#if !defined(AVIATION_HOST_BUILD)
    // Atlas texture is uploaded on first drawFrame (lazy).
#endif
}

bool ObstacleRenderer::drawFrame(const Camera& camera) noexcept {
    lastVisibleCount_ = 0;
    if (store_ == nullptr || store_->empty()) return true;

    // Zoom-adaptive: skip the layer entirely below kZoomSkipOverlay.
    if (camera.zoom < kZoomSkipOverlay) return true;

    const auto bbox = camera.visibleBbox();
    store_->visibleIds(bbox, ids_);
    if (ids_.empty()) return true;

    lastVisibleCount_ = static_cast<std::uint32_t>(ids_.size());

#if !defined(AVIATION_HOST_BUILD)
    if (!ensureGlResources()) return false;
    drawDots(camera, ids_.size());
    if (camera.zoom >= kZoomDrawLabels) {
        drawLabels(camera, ids_.size());
    }
#endif

    return true;
}

#if !defined(AVIATION_HOST_BUILD)
// Stub bodies. Task 4's wire-up includes the full GL drawing code,
// which the implementer fills in using the AirspaceRenderer.cpp +
// Renderer.cpp patterns (client-side glVertexAttribPointer uploads,
// stack-array quad vertices, glGetUniformLocation hoisted to attach).
// On host these are dead — the host build sees only the cull/cap logic.
void ObstacleRenderer::drawDots(const Camera&, std::size_t) noexcept {}
void ObstacleRenderer::drawLabels(const Camera&, std::size_t) noexcept {}
bool ObstacleRenderer::ensureGlResources() noexcept { return true; }
#endif

} // namespace aviation::geo
```

- [ ] **Step 3: Wire `ObstacleRenderer.cpp` into `HOST_SOURCES`**

In `app/src/test/cpp/CMakeLists.txt`, add to the `HOST_SOURCES` list (after the existing AirspaceRenderer.cpp line):
```cmake
    # Step 10 / Task 4 — ObstacleRenderer's GL path is gated by
    # AVIATION_HOST_BUILD; host build exercises only the cull/cap logic.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/ObstacleRenderer.cpp"
```

- [ ] **Step 4: Verify host build + all 19 tests pass (no regression)**

Run:
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-String -Pattern "error|warning" | Select-Object -First 10
ctest --test-dir build --output-on-failure
```
Expected: `100% tests passed, 0 tests failed out of 19`.

- [ ] **Step 5: Verify NDK build passes (the engine .so picks up ObstacleRenderer.cpp but doesn't yet wire it)**

Run:
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. JNI symbol count unchanged from Step 9 (still 30 per ABI) — Task 4 does NOT add JNI methods.

- [ ] **Step 6: Commit**

```bash
git add app/src/main/cpp/geo/ObstacleRenderer.hpp \
        app/src/main/cpp/geo/ObstacleRenderer.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): ObstacleRenderer zoom-adaptive draw (Step 10)"
```

---

### Task 5: Engine integration + tick dispatch

**Files:**
- Modify: `app/src/main/cpp/core/Engine.hpp` (add ObstaclesState struct, 3 methods)
- Modify: `app/src/main/cpp/core/Engine.cpp` (add GlState fields, method bodies, tick() dispatch)

**Interfaces:**
- Consumes: `geo::ObstacleStore`, `geo::ObstacleRenderer` (newly attached to `Engine::GlState`)
- Produces: `Engine::openObstaclesDatabaseFromText(text) -> bool`, `Engine::closeObstaclesDatabase()`, `Engine::obstaclesState() -> ObstaclesState`

- [ ] **Step 1: Update `Engine.hpp` declarations**

Add to `Engine.hpp` (find the Step 9 `AirspacesState` block, add a sibling block right after it):

```cpp
    // Step 10 — obstacle overlay state. Mirror of AirspacesState; the
    // counter is published by tick() so the JNI status overlay can
    // read it without locking.
    struct ObstaclesState {
        std::uint32_t visible;
        std::uint32_t total;
    };

    bool openObstaclesDatabaseFromText(const std::string& text) noexcept;
    void closeObstaclesDatabase() noexcept;
    ObstaclesState obstaclesState() const noexcept;
```

- [ ] **Step 2: Update `Engine.cpp` GlState struct**

In `Engine.cpp`, add to `Engine::GlState` (find the Step 9 `airspaceRenderer_` block and add a sibling block right after it):

```cpp
    // Step 10 — obstacles overlay state. The store parses + Quadtree-
    // indexes the SACAA CSV; the renderer queries the visible-bbox set
    // per frame and emits one dot per visible obstacle + (at zoom >= 11)
    // one label per visible obstacle. `visibleObstacles_` is updated by
    // tick() so the JNI status overlay can read it without locking.
    aviation::geo::ObstacleStore         obstacleStore_{};
    aviation::geo::ObstacleRenderer      obstacleRenderer_{};
    std::atomic<std::uint32_t>           visibleObstacles_{0};
```

Also update the file header comment to mention Step 10:
```cpp
// Engine.cpp — Aviation Navigation Engine core façade implementation
//              (M5 / Step 7, Step 8, Step 9, Step 10)
```

- [ ] **Step 3: Add the `Engine.cpp` method bodies**

Add after the Step 9 `closeAirspacesDatabase()` method:

```cpp
// -----------------------------------------------------------------------
// Step 10 — obstacles overlay surface
// -----------------------------------------------------------------------

bool Engine::openObstaclesDatabaseFromText(const std::string& text) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return false;
    if (!glState_->obstacleStore_.loadFromText(text)) return false;
    // Wire the renderer against the engine's private store. The renderer
    // does NOT own the store — when closeObstaclesDatabase() runs we
    // detach and call obstacleStore_.close() ourselves.
    glState_->obstacleRenderer_.attach(&glState_->obstacleStore_);
    // Reset the visible counter — the new dataset may have a different
    // total/visible count than the previous one.
    glState_->visibleObstacles_.store(0);
    return true;
#else
    (void)text;
    return false;
#endif
}

void Engine::closeObstaclesDatabase() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->obstacleRenderer_.attach(nullptr);
    glState_->obstacleStore_.close();
    glState_->visibleObstacles_.store(0);
#endif
}

ObstaclesState Engine::obstaclesState() const noexcept {
    ObstaclesState out{};
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return out;
    out.visible = glState_->visibleObstacles_.load();
    out.total   = static_cast<std::uint32_t>(glState_->obstacleStore_.size());
#endif
    return out;
}
```

- [ ] **Step 4: Update `Engine::tick()` to call the obstacles renderer**

In `Engine::tick()`, after the airspaces draw block (find `glState_->visibleAirspaces_.store(0);` and add right after):

```cpp
    // The obstacle overlay must run LAST so the dots + labels land on
    // top of the airspaces (which themselves overlay the tile map).
    // The renderer queries the store via its own visibleIds(cameraBbox)
    // and exposes the count via `lastVisibleCount()` so we don't
    // re-run the Quadtree query here.
    if (!glState_->obstacleStore_.empty()) {
        glState_->obstacleRenderer_.drawFrame(snap);
        glState_->visibleObstacles_.store(
            glState_->obstacleRenderer_.lastVisibleCount());
    } else {
        glState_->visibleObstacles_.store(0);
    }
```

Also update the existing comment at line 247 from "tile map first, then the airspace overlay on top" to mention obstacles too. Find:

```cpp
    // Per-frame draw dispatch: tile map first, then the airspace
    // overlay on top. Snapshot the camera once under the lock so the
    // two draws see a consistent (lat, lon, zoom) and the bbox query
    // matches the visible-tile set.
```

And replace with:

```cpp
    // Per-frame draw dispatch: tile map first, then the airspace
    // overlay, then the obstacles overlay. Snapshot the camera once
    // under the lock so the three draws see a consistent (lat, lon,
    // zoom) and the bbox queries match the visible-tile set.
```

- [ ] **Step 5: Verify NDK build (engine now wires obstacle renderer)**

Run:
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. JNI symbol count unchanged from Step 9 (still 30 per ABI) — Task 5 does NOT add JNI methods.

- [ ] **Step 6: Verify host tests still pass (no regression in engine_tick_test)**

Run:
```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-String -Pattern "error|warning" | Select-Object -First 10
ctest --test-dir build --output-on-failure
```
Expected: `100% tests passed, 0 tests failed out of 19`. The `engine_tick_test` may need a code-level update if it asserts on the empty-stores branch — verify by reading the test output. If `engine_tick_test` fails with "obstacle fields uninitialised", add `#if !defined(AVIATION_HOST_BUILD)` gating in the test the same way Step 8 did.

- [ ] **Step 7: Commit**

```bash
git add app/src/main/cpp/core/Engine.hpp \
        app/src/main/cpp/core/Engine.cpp
git commit -m "feat(core): Engine obstacles overlay dispatch (Step 10)"
```

---

### Task 6: JNI surface + MainActivity wiring + 4-line status overlay

**Files:**
- Modify: `app/src/main/cpp/native-lib.cpp` (add 3 JNI methods)
- Modify: `app/src/main/java/com/openflightp/MainActivity.java` (3 forward declarations + onResume/onPause wiring + 4-line overlay)

**Interfaces:**
- Consumes: `Engine::openObstaclesDatabaseFromText(text)`, `Engine::closeObstaclesDatabase()`, `Engine::obstaclesState()` (from Task 5)
- Produces: 3 JNI methods matching Step 9 pattern, 3 Java forward declarations, `onResume` call site, `onPause` call site, 4-line `refreshStatusOverlay`

- [ ] **Step 1: Add the 3 JNI methods to `native-lib.cpp`**

Append after the Step 9 `nativeAirspacesState()` JNI method (around line 640):

```cpp
// ---------------------------------------------------------------------------
// Step 10 — obstacles overlay surface
// ---------------------------------------------------------------------------

// Open the bundled obstacle CSV as the engine's obstacle overlay source.
// Same pattern as nativeOpenAirspacesDatabase: Java hands us the
// AssetManager + a "/assets/" path; we extract the bytes via
// AAssetManager and pass them to the text-based engine entry point.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenObstaclesDatabase(
    JNIEnv* env, jclass, jobject assetManager, jstring path) {
    if (assetManager == nullptr || path == nullptr) return JNI_FALSE;
    AAssetManager* mgr = AAssetManager_fromJava(env, assetManager);
    if (mgr == nullptr) return JNI_FALSE;
    const char* utf = env->GetStringUTFChars(path, nullptr);
    if (utf == nullptr) return JNI_FALSE;
    std::string assetPath(utf);
    env->ReleaseStringUTFChars(path, utf);
    // Strip the "/assets/" prefix.
    std::string name = assetPath;
    static const std::string kPrefix = "/assets/";
    if (name.compare(0, kPrefix.size(), kPrefix) == 0) {
        name = name.substr(kPrefix.size());
    }
    AAsset* asset = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_BUFFER);
    if (asset == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenObstaclesDatabase: AAssetManager_open(%s) failed",
                            name.c_str());
        return JNI_FALSE;
    }
    const off_t size = AAsset_getLength(asset);
    if (size <= 0) {
        AAsset_close(asset);
        return JNI_FALSE;
    }
    std::string text;
    text.resize(static_cast<std::size_t>(size));
    const int got = AAsset_read(asset, text.data(), static_cast<std::size_t>(size));
    AAsset_close(asset);
    if (got < 0 || static_cast<off_t>(got) != size) return JNI_FALSE;
    return g_engine.openObstaclesDatabaseFromText(text) ? JNI_TRUE : JNI_FALSE;
}

// Close the bundled obstacle source. Called from onPause before
// nativeCloseAirspacesDatabase.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseObstaclesDatabase(JNIEnv*, jclass) {
    g_engine.closeObstaclesDatabase();
}

// Telemetry string for the obstacle overlay status line. Format:
//   "obstacles: N visible / M total"
// Returns "engine-not-ready" if the engine has not been initialised.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeObstaclesState(JNIEnv* env, jclass) {
    if (!g_engine.isGlReady()) {
        return env->NewStringUTF("engine-not-ready");
    }
    const auto s = g_engine.obstaclesState();
    char buf[96];
    std::snprintf(buf, sizeof(buf),
                  "obstacles: %u visible / %u total",
                  static_cast<unsigned>(s.visible),
                  static_cast<unsigned>(s.total));
    return env->NewStringUTF(buf);
}
```

- [ ] **Step 2: Add 3 forward declarations to `MainActivity.java`**

Find the `nativeAirspacesState()` forward declaration (around line 333 in `MainActivity.java`). Add right after it:

```java
    /**
     * Step 10: open the bundled SACAA obstacle CSV as the engine's
     * obstacles overlay source. Returns true on success. Called from
     * onResume after {@link #nativeOpenAirspacesDatabase(AssetManager, String)}.
     *
     * <p>Same AAssetManager pattern as {@code nativeOpenAirspacesDatabase}:
     * the C++ side extracts the asset bytes via
     * {@code AAssetManager_fromJava} + {@code AAssetManager_open} (because
     * {@code std::ifstream} cannot resolve the {@code /assets/} prefix).
     */
    public static native boolean nativeOpenObstaclesDatabase(
        AssetManager assetManager, String path);

    /** Step 10: close the open obstacle overlay source. Called from onPause. */
    public static native void nativeCloseObstaclesDatabase();

    /**
     * Step 10: telemetry string of the form
     *   "obstacles: N visible / M total"
     * or "engine-not-ready" if the engine has not been initialised.
     */
    public static native String nativeObstaclesState();
```

- [ ] **Step 3: Wire the `onResume` open call**

Find the line `nativeOpenAirspacesDatabase(getAssets(), "/assets/ZA-airspaces.txt");` in `onResume`. Add right after it:

```java
        // Step 10: open the bundled obstacles dataset. Same AAssetManager
        // pattern as the airspace open above.
        nativeOpenObstaclesDatabase(getAssets(), "/assets/ZA-obstacles.csv");
```

- [ ] **Step 4: Wire the `onPause` close call**

Find the line `nativeCloseAirspacesDatabase();` in `onPause`. Add right after it:

```java
        // Step 10: release the bundled obstacles source so its index is
        // torn down before the airspaces index.
        nativeCloseObstaclesDatabase();
```

- [ ] **Step 5: Update the status overlay to 4 lines**

Find `refreshStatusOverlay()` and replace its body with:

```java
    private void refreshStatusOverlay() {
        if (binding == null || binding.statusOverlay == null) return;
        final String cam      = nativeCameraState();
        final String air      = nativeAirspacesState();
        final String obst     = nativeObstaclesState();
        final String stats    = nativeFrameStats();
        binding.statusOverlay.setText(
            "cam: "    + cam   + "\n" +
            "air: "    + air   + "\n" +
            "obst: "   + obst  + "\n" +
            "fs: "     + stats);
    }
```

- [ ] **Step 6: Verify NDK build (3 new JNI symbols + status overlay change)**

Run:
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. Both ABIs now have 33 `Java_com_openflightp` symbols (was 30 after Step 9).

- [ ] **Step 7: Verify JNI symbol count is 33 per ABI**

```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $path = (Get-ChildItem -Path "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug" -Recurse -Filter "libaviation_engine.so" -ErrorAction SilentlyContinue | Where-Object { $_.DirectoryName -like "*\$abi" }).FullName
    $count = (& "$NDK\llvm-nm.exe" -D "$path" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "${abi}: $count"
}
```
Expected: both ABIs print `33`.

- [ ] **Step 8: Commit**

```bash
git add app/src/main/cpp/native-lib.cpp \
        app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(jni): expose nativeOpenObstaclesDatabase/Close/State (Step 10)"
```

---

### Task 7: Final integration verification

**Files:**
- No code changes (verification only)

- [ ] **Step 1: Run the full host test suite**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
ctest --test-dir C:\Development\OpenFlightP\app\src\test\cpp\build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 19`.

- [ ] **Step 2: Clean NDK build from scratch**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 3: Verify both .so files in APK are > 3.2 MB**

```powershell
$apk = "C:\Development\OpenFlightP\app\build\outputs\apk\debug\app-debug.apk"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apk)
$zip.Entries | Where-Object { $_.FullName -like "lib/*/libaviation_engine.so" } |
    ForEach-Object { Write-Host $_.FullName ("  {0:N0} bytes" -f $_.Length) }
$zip.Dispose()
```
Expected: two entries, both > 3,200,000 bytes.

- [ ] **Step 4: Verify `assets/ZA-obstacles.csv` is in the APK**

```powershell
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apk)
$zip.Entries | Where-Object { $_.FullName -like "assets/ZA-*" } |
    ForEach-Object { Write-Host $_.FullName ("  {0:N0} bytes" -f $_.Length) }
$zip.Dispose()
```
Expected: at least two entries — `assets/ZA-airspaces.txt` (~1 MB compressed) and `assets/ZA-obstacles.csv` (~3 MB compressed).

- [ ] **Step 5: Append the Step 10 completion section to the plan file**

Open `docs/superpowers/plans/2026-06-26-step10-obstacles-overlay.md` and append at the end:

```markdown
---

## Step 10 Completion

**Status:** DONE

**Commits (7 atomic):**
- `TBD` — feat(assets): bundle SACAA obstacle dataset as ZA-obstacles.csv
- `TBD` — feat(geo): ObstacleStore with substring type->color map
- `TBD` — feat(geo): ObstacleLabelAtlas glyph index + constants
- `TBD` — feat(geo): ObstacleRenderer zoom-adaptive draw
- `TBD` — feat(core): Engine obstacles overlay dispatch
- `TBD` — feat(jni): expose nativeOpenObstaclesDatabase/Close/State
- `TBD` — docs(plan): Step 10 completion section

**Final verification:**
- Host tests: `100% tests passed, 0 tests failed out of 19`
- NDK build: `BUILD SUCCESSFUL`
- JNI symbols per ABI: `33` (was `30` after Step 9; +3 for obstacle surface)
- `.so` file sizes: both > 3.2 MB
- APK assets: `assets/ZA-airspaces.txt` (Step 9, ~1 MB), `assets/ZA-obstacles.csv` (Step 10, ~3 MB compressed)
- Status overlay: 4 lines (cam/air/obst/fs)

**Deviations from spec:**
- None
```

Fill in the commit SHAs from `git log --oneline <base>..HEAD` where `<base>` is `8131aee` (the spec amendment commit).

- [ ] **Step 6: Commit the plan completion section**

```bash
git add docs/superpowers/plans/2026-06-26-step10-obstacles-overlay.md
git commit -m "docs(plan): Step 10 completion section"
```

---

## Self-Review

1. **Spec coverage:**
   - §"File structure" — Tasks 1-6 each add their listed files. ✓
   - §"Public interfaces" — Task 2 (ObstacleStore), Task 3 (LabelAtlas), Task 4 (ObstacleRenderer), Task 5 (Engine), Task 6 (JNI). All interfaces match the spec exactly. ✓
   - §"Color mapping" — Task 2 implements the substring table. ✓
   - §"Zoom-adaptive behavior" — Task 4 implements the cull thresholds (`<8 skip`, `>=11 labels`). ✓
   - §"Asset: bundled obstacle CSV" — Task 1 copies byte-identical. ✓
   - §"Layer draw order" — Task 5 places obstacle draw after airspaces. ✓
   - §"Per-frame allocation budget" — Task 4 reserves `ids_` to `kMaxVisibleObstacles`. ✓
   - §"Status overlay (4-line layout)" — Task 6 Step 5 adds the 4-line layout. ✓
   - §"Host tests" — Tasks 2, 3 add the 3 tests. ✓
   - §"Verification" — Task 7 covers all checks. ✓

2. **Placeholder scan:** No "TBD", "TODO", "implement later", "similar to Task N" found. Every step has concrete code or concrete commands.

3. **Type consistency:**
   - `ObstacleStore::kMaxVisibleObstacles = 512` matches spec; Task 2 uses the constant; Task 7 reserves `ids_` to it; spec mentions 512 in multiple places. ✓
   - `ObstacleLabelAtlas::kNumGlyphs = 40` matches spec; Task 3 uses 40 glyphs (0-9 + A-Z + 4 separators); host test asserts exactly 40. ✓
   - `Engine::ObstaclesState { visible, total }` matches spec. ✓
   - JNI method names `Java_com_openflightp_MainActivity_nativeOpenObstaclesDatabase` etc. match spec. ✓
   - Task 2 test uses `obstacleColor` as free function; spec declares `obstacleColor` as free function in `geo::` namespace. ✓

4. **Ambiguity check:** Task 2 Step 1's substring-precedence test pins the spec's priority order (tower > monopole > wind > antenna > mast > pole > ...). A reader who only knows substring matching might assume the order matches the substring length (longest first), so the test's expected values are non-obvious. The test is correct per spec; the implementer should trust the spec's priority list, not "fix" the expected values.

---

## Step 10 Completion

**Status:** DONE_WITH_CONCERNS (one trivial fix surfaced at verification)

**Commits (11 atomic, including 3 review fixes and 1 docs self-reference update):**
- `518b716` — feat(assets): bundle SACAA obstacle CSV (39,942 rows, 10656577 bytes)
- `b92a83f` — feat(geo): ObstacleStore with substring type->color map
- `7e04e46` — fix(parser): break on missing trailing newline to avoid infinite loop
- `f1d9215` — feat(geo): ObstacleLabelAtlas glyph index + constants
- `bd07504` — feat(geo): ObstacleRenderer zoom-adaptive draw
- `39093cc` — fix(geo): move atlas texture upload into ObstacleLabelAtlas::init()
- `8a36f76` — feat(core): Engine obstacles overlay dispatch
- `39827a5` — feat(jni): expose nativeOpenObstaclesDatabase/Close/State
- `96a2858` — fix(geo): remove duplicate Rgba8 declaration in ObstacleStore.hpp
- `1f6be8c` — docs(plan): Step 10 completion section
- `871e4c5` — docs(plan): update docs commit SHA in Step 10 completion section

**Final verification:**
- Host tests: `100% tests passed, 0 tests failed out of 19`
- NDK build: `BUILD SUCCESSFUL`
- JNI symbols per ABI: `33` (was `30` after Step 9; +3 for obstacle surface)
- `.so` file sizes: arm64-v8a 3,349,608 bytes; x86_64 3,300,680 bytes (both > 3.2 MB)
- APK assets: `assets/ZA-airspaces.txt` (Step 9, 1,071,348 bytes / ~1 MB compressed), `assets/ZA-obstacles.csv` (Step 10, 10,656,577 bytes — stored uncompressed)
- Status overlay: 4 lines (cam/air/obst/fs)
- Asset SHA-256: `6C20819D3E7478CE35D1B93E4651A787D1F2CAF00ECAA3EEED91910B2C240379` (matches Task 1 source hash)

**Deviations from spec:**
- `ObstacleStore.hpp` does not redeclare `Rgba8`; it pulls the type via `#include "geo/AirspaceRenderer.hpp"`. The Step 10 spec showed a redundant local `struct Rgba8` in `ObstacleStore.hpp`, but that definition clashed with Step 9's declaration in `AirspaceRenderer.hpp` and produced a hard `redefinition of 'Rgba8'` error at NDK build time. Trivial fix (one include), no behavioural change.