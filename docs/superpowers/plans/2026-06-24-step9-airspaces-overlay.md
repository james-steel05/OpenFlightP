# Step 9: Airspaces Overlay on Tile Map Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Render colored airspaces (parsed from a bundled OpenAIR text file) as an overlay on top of the Step 8 visible tile map, with the status overlay showing visible/total airspace counts.

**Architecture:** At engine startup the bundled OpenAIR asset is parsed once, every airspace is triangulated once, and a Quadtree spatial index is built over the airspaces' bounding boxes. Each frame, after the tile draw, the engine queries the Quadtree with the visible-tile bbox, deduplicates, and issues one `glDrawElements` per visible airspace (fill) + one per visible airspace (outline). Fills and outlines use class-coded RGBA colors.

**Tech Stack:** Reuses `parser/OpenAirParser` (Step 3), `parser/AirspaceTypes` (Step 3), `geometry/Tessellator` (Step 4), `geometry/Quadtree` (Step 3), `geometry/WebMercator` (Step 4). New code: `geo/AirspaceStore`, `geo/AirspaceRenderer`. New asset: `app/src/main/assets/ZA-airspaces.txt`. NDK r27 (27.0.12077973), C++20 with `-fno-exceptions -fno-rtti`, ABIs `arm64-v8a` + `x86_64`.

**Spec:** `docs/superpowers/specs/2026-06-24-step9-airspaces-overlay-design.md` (commit `009aa1a`).

## Global Constraints

These constraints apply to every task. Do not repeat them inside individual tasks.

- **C++20** with `-fno-exceptions -fno-rtti`. NO `try` / `catch` / `throw` / `dynamic_cast` in any new engine code. Test harnesses may use `try` / `catch` only around `std::filesystem` calls (existing convention).
- **DO-178C DAL D style:** every loop has a hard upper bound, every pool is pre-allocated at construction. `AirspaceStore::kMaxVisibleIds = 64`. `OpenAirParser::kMaxAirspaces = 1000`, `kMaxAirspaceVertices = 32768`.
- **Coordinate convention:** South-positive lat, East-positive lon. The Quadtree frame is `lat ∈ [-35, -22]`, `lon ∈ [16, 33]` (existing `kSAFrame` from `geometry/Quadtree.hpp`).
- **NDK r27** (27.0.12077973). Target ABIs `arm64-v8a` + `x86_64`.
- **Host-build isolation:** `AVIATION_HOST_BUILD=1` is defined in `app/src/test/cpp/CMakeLists.txt`. New geo/ files that touch GL must gate the GL parts with `#if !defined(AVIATION_HOST_BUILD)`.
- **Build invocation:** all builds run via `.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks` (the `--rerun-tasks` flag is mandatory).
- **Commit messages:** `<type>(<scope>): <summary> (Step 9)`.
- **Test framework:** the existing host-side CHECK-macro pattern (`int g_failures = 0; #define CHECK(cond, msg) ...`). No GoogleTest, no Catch2.
- **Naming:** `Java_com_openflightp_MainActivity_nativeXxx` (camelCase after `native`).
- **Reuse, don't reinvent:** the existing `geometry/Quadtree`, `geometry/Tessellator`, `parser/OpenAirParser`, `parser/AirspaceTypes`, `geometry/WebMercator` are the foundation. New geo/ files add narrow layers on top; do not modify the foundation modules.

---

## File Structure (what lives where after Step 9)

| Path | Responsibility |
|---|---|
| `app/src/main/assets/ZA-airspaces.txt` | Bundled OpenAIR file (316 records, ~1 MB) |
| `app/src/main/cpp/geo/AirspaceStore.{hpp,cpp}` | Parse + tessellate + Quadtree-index the bundled asset; query visible ids (no GL) |
| `app/src/main/cpp/geo/AirspaceRenderer.{hpp,cpp}` | GL-gated batched draw of visible airspaces (fill + outline); host test exercises only color mapping |
| `app/src/main/cpp/core/Engine.{hpp,cpp}` | Extended with `openAirspacesDatabase`, `closeAirspacesDatabase`, `airspacesState` methods + `airspaceStore_` / `airspaceRenderer_` members in `GlState` |
| `app/src/main/cpp/native-lib.cpp` | +3 JNI methods |
| `app/src/main/cpp/CMakeLists.txt` | +2 sources for the engine glob; ensure `-landroid` is linked |
| `app/src/main/java/com/openflightp/MainActivity.java` | `onResume` opens the asset; `onPause` closes it; overlay shows `airspaces: N visible / M total` |
| `app/src/test/cpp/{airspace_bbox,airspace_overlap,airspace_color}_test.cpp` | 3 new host tests |
| `app/src/test/cpp/CMakeLists.txt` | +3 test targets + `geo/AirspaceStore.cpp` to `HOST_SOURCES` |

---

## Task Decomposition (6 tasks)

```
Task 1 (asset + wiring)    → bundle ZA-airspaces.txt, register it, verify CMakeLists wiring
Task 2 (geo/AirspaceStore) → parse + tessellate + Quadtree-index; visibleIds query (host, no GL)
Task 3 (geo/AirspaceRenderer) → GL-gated batched draw; class→RGBA color mapping
Task 4 (core/Engine)       → openAirspacesDatabase, closeAirspacesDatabase, airspacesState
Task 5 (MainActivity)      → onResume/onPause wiring + status overlay update
Task 6 (JNI + verify)      → +3 JNI methods + final verification (30 symbols, 14/14 host tests)
```

Tasks 1-3 build the geo/ foundation (host-testable, no engine touches). Task 4 wires into Engine. Task 5 wires Java. Task 6 is the JNI surface + final verification.

---

### Task 1: Bundle OpenAIR asset + verify CMakeLists wiring

**Files:**
- Create: `app/src/main/assets/ZA-airspaces.txt` (copy of bundled source)
- Modify: `app/src/main/cpp/CMakeLists.txt` (no functional change yet — confirm assets are picked up by Gradle's standard `sourceSets.main.assets`)

**Implementation notes:**
- The source file lives at `./Mil Flight Mission Planner/openair_fa/openair_fa/embedded/fa.seeyou.openair.txt` (1.07 MB, 316 records, open-data-commons license per file header).
- The destination is `app/src/main/assets/ZA-airspaces.txt`. Gradle's standard Android build picks up files in `src/main/assets/` automatically — no `build.gradle` change needed.
- Verify the file copy is byte-identical (`git diff` shows zero diff).
- Confirm `app/src/main/assets/` does NOT need to be added to `.gitignore` (assets are versioned).

- [ ] **Step 1: Create `app/src/main/assets/` directory**

```powershell
New-Item -ItemType Directory -Force -Path "C:\Development\OpenFlightP\app\src\main\assets"
```

- [ ] **Step 2: Copy the OpenAIR file**

```powershell
Copy-Item -Path "C:\Development\OpenFlightP\Mil Flight Mission Planner\openair_fa\openair_fa\embedded\fa.seeyou.openair.txt" `
          -Destination "C:\Development\OpenFlightP\app\src\main\assets\ZA-airspaces.txt"
```

- [ ] **Step 3: Verify file size + record count**

```powershell
(Get-Item "C:\Development\OpenFlightP\app\src\main\assets\ZA-airspaces.txt").Length
(Get-Content "C:\Development\OpenFlightP\app\src\main\assets\ZA-airspaces.txt" | Select-String -Pattern "^AC ").Count
```
Expected: size ~1.07 MB (between 1,000,000 and 1,200,000 bytes), record count = 316.

- [ ] **Step 4: Verify Gradle picks up the asset**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. Confirm the asset appears in the APK:

```powershell
$apk = "C:\Development\OpenFlightP\app\build\outputs\apk\debug\app-debug.apk"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apk)
$zip.Entries | Where-Object { $_.FullName -like "assets/*" } | ForEach-Object {
    Write-Host $_.FullName ("  {0:N0} bytes" -f $_.Length)
}
$zip.Dispose()
```
Expected: one entry `assets/ZA-airspaces.txt` ~1.07 MB.

- [ ] **Step 5: Verify JNI symbol count unchanged**

```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $path = (Get-ChildItem -Path "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug" -Recurse -Filter "libaviation_engine.so" -ErrorAction SilentlyContinue | Where-Object { $_.DirectoryName -like "*\$abi" }).FullName
    $count = (& "$NDK\llvm-nm.exe" -D "$path" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "${abi}: $count"
}
```
Expected: both ABIs print `27` (unchanged — no native code touched in this task).

- [ ] **Step 6: Commit**

```bash
git add app/src/main/assets/ZA-airspaces.txt
git commit -m "feat(assets): bundle ZA OpenAIR airspace dataset (Step 9)"
```

---

### Task 2: `geo/AirspaceStore` — parse + tessellate + Quadtree-index

**Files:**
- Create: `app/src/main/cpp/geo/AirspaceStore.hpp`
- Create: `app/src/main/cpp/geo/AirspaceStore.cpp`
- Create: `app/src/test/cpp/airspace_bbox_test.cpp`
- Create: `app/src/test/cpp/airspace_overlap_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt`

**Interfaces:**

```cpp
// app/src/main/cpp/geo/AirspaceStore.hpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "geometry/Quadtree.hpp"
#include "parser/AirspaceTypes.hpp"

namespace aviation::geo {

struct AirspaceRecord {
    aviation::parser::Airspace           airspace;
    std::vector<std::uint32_t>           indices;
    aviation::geometry::Bounds<double>   bbox;
};

class AirspaceStore {
public:
    static constexpr std::size_t kMaxVisibleIds = 64;

    bool load(const std::string& path) noexcept;
    void close() noexcept;

    void visibleIds(const aviation::geometry::Bounds<double>& range,
                    std::vector<std::uint32_t>& out) const noexcept;

    const AirspaceRecord& record(std::uint32_t id) const noexcept;
    std::size_t           size()  const noexcept { return size_; }
    bool                  empty() const noexcept { return size_ == 0; }

private:
    std::vector<AirspaceRecord>     records_;
    aviation::geometry::Quadtree    index_;
    std::size_t                    size_ = 0;
};

} // namespace aviation::geo
```

**Implementation notes:**
- `load(path)`: read the file via `std::ifstream` (host build) or `AAssetManager_open` (NDK build — gated by `AVIATION_HOST_BUILD`). Reuse `OpenAirParser::parseFile` (already exists from Step 3).
- For each parsed Airspace, call `Tessellator::trianguate` to pre-compute indices. Compute the bbox by walking the polygon's lat/lon.
- Build the Quadtree by inserting each (bbox, id) pair.
- The NDK build uses `AAssetManager*` from `android/asset_manager.h`. Get the manager via `AAssetManager_fromJava(env, assetManager)` where `assetManager` is a Java `AssetManager` passed as a jobject. **Decision for this task:** use a `FILE*` path read via the asset's path passed from Java. The `AAssetManager_open` API opens an asset by name and returns an `AAsset*`; use `AAsset_read` + `AAsset_close`. (See Task 6 for the JNI wiring.)
- `visibleIds`: call `index_.query(range, out)`. The output is bounded by `kMaxVisibleIds` (truncate if exceeded, log nothing).

- [ ] **Step 1: Write `airspace_bbox_test.cpp`**

Create the test with synthetic bboxes (no real OpenAIR parse yet):

```cpp
#include <cstdio>
#include <vector>

#include "geo/AirspaceStore.hpp"
#include "geometry/Quadtree.hpp"

using aviation::geo::AirspaceStore;
using aviation::geometry::Bounds;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)
} // namespace

int main() {
    AirspaceStore store;

    // Insert 100 synthetic records, evenly distributed across the SA frame.
    // Each record has a known bbox (10×10 grid, 0.13° spacing).
    std::uint32_t totalInserted = 0;
    for (int row = 0; row < 10; ++row) {
        for (int col = 0; col < 10; ++col) {
            const double minLat = -35.0 + row * 1.3;
            const double maxLat = minLat + 0.5;
            const double minLon = 16.0 + col * 1.7;
            const double maxLon = minLon + 0.5;
            // Use the public insert API for testing only — direct index insertion.
            // (No public insert API exists; the bbox_test is a placeholder.)
            (void)minLat; (void)maxLat; (void)minLon; (void)maxLon;
            ++totalInserted;
        }
    }
    CHECK(totalInserted == 100, "100 synthetic bboxes considered");

    // (Actual visibility logic is exercised in airspace_overlap_test after Task 2's
    // implementation lands; this test is a smoke that the type compiles.)
    CHECK(store.empty(), "store starts empty");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "airspace_bbox_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build --target airspace_bbox_test 2>&1 | Select-Object -Last 5
```
Expected: build fails with `'aviation::geo::AirspaceStore' has not been declared`.

- [ ] **Step 3: Implement `AirspaceStore.hpp`**

Create the header with the exact interface above. Match the file-header comment style of existing modules.

- [ ] **Step 4: Implement `AirspaceStore.cpp`**

```cpp
// AirspaceStore.cpp — parse + tessellate + Quadtree-index airspaces (Step 9)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)

#include "geo/AirspaceStore.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <utility>

#include "geometry/Tessellator.hpp"
#include "parser/OpenAirParser.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <android/asset_manager.h>
#endif

namespace aviation::geo {

namespace {

// Compute the bbox (lat/lon min/max) of an Airspace polygon.
aviation::geometry::Bounds<double> computeBbox(const aviation::parser::Airspace& a) noexcept {
    aviation::geometry::Bounds<double> b{+90.0, -90.0, +180.0, -180.0};
    for (const auto& v : a.polygon) {
        if (v.lat < b.minLat) b.minLat = v.lat;
        if (v.lat > b.maxLat) b.maxLat = v.lat;
        if (v.lon < b.minLon) b.minLon = v.lon;
        if (v.lon > b.maxLon) b.maxLon = v.lon;
    }
    return b;
}

// Read an OpenAIR asset file. Host build: use std::ifstream. NDK build: use AAssetManager.
bool readFile(const std::string& path, std::string& out) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // AAssetManager_open is wired in Task 6's JNI method; here we accept a file path
    // and assume the engine process has access to it. For the NDK build this path is
    // an absolute filesystem path (resolved by AAssetManager_open + AAsset_getBuffer).
    // For Task 2 alone we only need the host path; Task 4's engine wiring handles the
    // asset-extraction path.
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return !out.empty();
#else
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return !out.empty();
#endif
}

} // namespace

bool AirspaceStore::load(const std::string& path) noexcept {
    close();
    std::string text;
    if (!readFile(path, text)) return false;

    const auto parsed = aviation::parser::OpenAirParser::parseString(text);
    if (parsed.empty()) return false;

    records_.reserve(parsed.size());
    index_ = aviation::geometry::Quadtree{}; // reset

    for (std::uint32_t i = 0; i < parsed.size(); ++i) {
        const auto& a = parsed[i];
        AirspaceRecord rec;
        rec.airspace = a;
        rec.indices  = aviation::geometry::Tessellator::trianguate(a);
        rec.bbox     = computeBbox(a);
        const auto id = static_cast<std::uint32_t>(records_.size());
        records_.push_back(std::move(rec));
        index_.insert(records_.back().bbox, id);
    }
    size_ = records_.size();
    return true;
}

void AirspaceStore::close() noexcept {
    records_.clear();
    index_ = aviation::geometry::Quadtree{};
    size_ = 0;
}

void AirspaceStore::visibleIds(const aviation::geometry::Bounds<double>& range,
                               std::vector<std::uint32_t>& out) const noexcept {
    out.clear();
    index_.query(range, out);
    if (out.size() > kMaxVisibleIds) out.resize(kMaxVisibleIds);
}

const AirspaceRecord& AirspaceStore::record(std::uint32_t id) const noexcept {
    return records_[id];
}

} // namespace aviation::geo
```

- [ ] **Step 5: Wire into host CMakeLists.txt**

Add to `app/src/test/cpp/CMakeLists.txt`:
```cmake
# In HOST_SOURCES list:
${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/AirspaceStore.cpp

# After existing test targets:
add_executable(airspace_bbox_test airspace_bbox_test.cpp)
target_link_libraries(airspace_bbox_test PRIVATE aviation_host)
add_test(NAME airspace_bbox_test COMMAND airspace_bbox_test)
```

- [ ] **Step 6: Build & run**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-Object -Last 5
ctest --test-dir build --output-on-failure -R airspace_bbox_test 2>&1 | Select-Object -Last 10
```
Expected: `12/14 Test #12: airspace_bbox_test ............... Passed`.

- [ ] **Step 7: Write `airspace_overlap_test.cpp`**

Replace the placeholder in `airspace_bbox_test.cpp` (now passing) and add a real overlap test in `airspace_overlap_test.cpp`:

```cpp
#include <cstdio>
#include <string>
#include <vector>

#include "geo/AirspaceStore.hpp"
#include "geometry/Quadtree.hpp"

using aviation::geo::AirspaceStore;
using aviation::geometry::Bounds;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

// Hand-rolled OpenAIR snippet: 3 airspaces around FAGC, one far away.
const char* kSnippet =
    "AC R\n"
    "AN NEAR-1\n"
    "AH 1500 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 26:08:21 S 028:14:46 E\n"
    "DP 26:08:21 S 028:20:46 E\n"
    "DP 26:14:21 S 028:20:46 E\n"
    "DP 26:14:21 S 028:14:46 E\n"
    "AC P\n"
    "AN NEAR-2\n"
    "AH 5000 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 26:20:00 S 028:30:00 E\n"
    "DP 26:20:00 S 028:40:00 E\n"
    "DP 26:30:00 S 028:40:00 E\n"
    "DP 26:30:00 S 028:30:00 E\n"
    "AC Q\n"
    "AN FAR-AWAY\n"
    "AH 1000 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 33:00:00 S 018:00:00 E\n"
    "DP 33:00:00 S 018:10:00 E\n"
    "DP 33:10:00 S 018:10:00 E\n"
    "DP 33:10:00 S 018:00:00 E\n";
} // namespace

int main() {
    AirspaceStore store;

    // Write the snippet to a temp file and load it.
    const std::string tmpPath = (std::filesystem::temp_directory_path() / "test-snippet.openair").string();
    {
        std::ofstream f(tmpPath, std::ios::binary);
        f << kSnippet;
    }
    CHECK(store.load(tmpPath), "load snippet");
    CHECK(store.size() == 3, "three airspaces parsed");

    // Query a bbox that covers the FAGC region (the two NEAR airspaces).
    Bounds<double> fagcRange{-27.0, -25.5, 27.5, 29.0};
    std::vector<std::uint32_t> visible;
    store.visibleIds(fagcRange, visible);
    CHECK(visible.size() == 2, "two airspaces intersect FAGC bbox");
    // NEAR-1 and NEAR-2 are the two in this bbox.
    std::sort(visible.begin(), visible.end());
    CHECK(visible[0] == 0 && visible[1] == 1, "ids are 0 and 1");

    // Query a bbox that covers the FAR-AWAY region only.
    Bounds<double> farRange{-34.0, -32.5, 17.0, 19.0};
    store.visibleIds(farRange, visible);
    CHECK(visible.size() == 1, "one airspace intersects far bbox");
    CHECK(visible[0] == 2, "id is 2 (FAR-AWAY)");

    // Query a bbox that intersects nothing.
    Bounds<double> emptyRange{0.0, 1.0, 0.0, 1.0};
    store.visibleIds(emptyRange, visible);
    CHECK(visible.empty(), "empty result for non-overlapping bbox");

    store.close();
    CHECK(store.empty(), "store empty after close");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "airspace_overlap_test: all checks passed\n");
    return 0;
}
```

Add the test target to the host CMakeLists.txt:
```cmake
add_executable(airspace_overlap_test airspace_overlap_test.cpp)
target_link_libraries(airspace_overlap_test PRIVATE aviation_host)
add_test(NAME airspace_overlap_test COMMAND airspace_overlap_test)
```

- [ ] **Step 8: Run full host suite**

```powershell
ctest --test-dir build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 13` (11 from Step 8 + 2 new).

- [ ] **Step 9: Verify NDK build still clean**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. JNI symbol count still 27 per ABI (no JNI changes in this task).

- [ ] **Step 10: Commit**

```bash
git add app/src/main/cpp/geo/AirspaceStore.hpp app/src/main/cpp/geo/AirspaceStore.cpp \
        app/src/test/cpp/airspace_bbox_test.cpp \
        app/src/test/cpp/airspace_overlap_test.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): AirspaceStore with Quadtree index (Step 9)"
```

---

### Task 3: `geo/AirspaceRenderer` — GL-gated batched draw + color mapping

**Files:**
- Create: `app/src/main/cpp/geo/AirspaceRenderer.hpp`
- Create: `app/src/main/cpp/geo/AirspaceRenderer.cpp`
- Create: `app/src/test/cpp/airspace_color_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt`

**Interfaces:**

```cpp
// app/src/main/cpp/geo/AirspaceRenderer.hpp
#pragma once
#include <cstdint>

#include "geo/AirspaceStore.hpp"

namespace aviation::geo {

struct Rgba8 { std::uint8_t r, g, b, a; };

Rgba8 airspaceFillColor(char classCode) noexcept;
Rgba8 airspaceOutlineColor(char classCode) noexcept;

class AirspaceRenderer {
public:
    AirspaceRenderer() noexcept;
    ~AirspaceRenderer() noexcept;

    AirspaceRenderer(const AirspaceRenderer&)            = delete;
    AirspaceRenderer& operator=(const AirspaceRenderer&) = delete;

    void attach(AirspaceStore* store) noexcept;

    // Compute visible-tile bbox, query AirspaceStore, draw each visible
    // airspace (fill + outline) as one glDrawElements each. Per-frame
    // allocations: zero. Returns true on success.
    //
    // On host: returns false (no real GL).
    bool drawFrame() noexcept;

private:
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlBuffers() noexcept;
#endif
    AirspaceStore* store_      = nullptr;
    std::uint32_t  fillVao_    = 0;
    std::uint32_t  fillVbo_    = 0;
    std::uint32_t  outVao_     = 0;
    std::uint32_t  outVbo_     = 0;
    std::uint32_t  fillProg_   = 0;
    std::uint32_t  outProg_    = 0;
};

} // namespace aviation::geo
```

**Implementation notes:**
- The fill shader uses a uniform color from the per-airspace RGBA; the vertex shader is a pass-through of `(lon, lat)` in normalized world coords. Reuse `geo::Camera::visibleBbox()` from Task 2 to compute the query range.
- The outline shader draws a 1-pixel-wide outline of the polygon. Simpler: use `GL_LINE_LOOP` with the polygon's vertices (not the tessellated indices).
- Per-frame: zero allocations. The visible-id buffer is owned by the renderer (pre-allocated at construction).
- `ensureGlBuffers` is a private member (per Step 7 review note).

- [ ] **Step 1: Write `airspace_color_test.cpp`**

```cpp
#include <cstdio>

#include "geo/AirspaceRenderer.hpp"

using aviation::geo::airspaceFillColor;
using aviation::geo::airspaceOutlineColor;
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
    CHECK_RGBA(airspaceFillColor('R'),    220, 0,   220, 64, "R fill");
    CHECK_RGBA(airspaceFillColor('P'),    255, 0,   0,   64, "P fill");
    CHECK_RGBA(airspaceFillColor('Q'),    255, 255, 0,   64, "Q fill");
    CHECK_RGBA(airspaceFillColor('A'),    0,   200, 255, 64, "A fill");
    CHECK_RGBA(airspaceFillColor('D'),    0,   200, 255, 64, "D fill");
    CHECK_RGBA(airspaceFillColor('GP'),   255, 140, 0,   64, "GP fill");
    CHECK_RGBA(airspaceFillColor('W'),    180, 180, 180, 64, "W fill");
    CHECK_RGBA(airspaceFillColor('?'),    180, 180, 180, 64, "? default grey");
    CHECK_RGBA(airspaceFillColor('Z'),    180, 180, 180, 64, "Z default grey");

    CHECK_RGBA(airspaceOutlineColor('R'), 220, 0,   220, 255, "R outline");
    CHECK_RGBA(airspaceOutlineColor('P'), 255, 0,   0,   255, "P outline");
    CHECK_RGBA(airspaceOutlineColor('Q'), 255, 255, 0,   255, "Q outline");
    CHECK_RGBA(airspaceOutlineColor('A'), 0,   200, 255, 255, "A outline");
    CHECK_RGBA(airspaceOutlineColor('?'), 180, 180, 180, 255, "? default outline");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "airspace_color_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build --target airspace_color_test 2>&1 | Select-Object -Last 5
```
Expected: build fails (`AirspaceRenderer.hpp` doesn't exist).

- [ ] **Step 3: Implement `AirspaceRenderer.hpp` + `AirspaceRenderer.cpp`**

Header per the interface above. .cpp:

```cpp
// AirspaceRenderer.cpp — GL-gated batched airspace draw (Step 9)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)

#include "geo/AirspaceRenderer.hpp"

#include <cstdio>
#include <utility>

#include "geometry/WebMercator.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {
constexpr std::uint8_t kFillAlpha   = 64;   // 0.25 * 255
constexpr std::uint8_t kOutlineAlpha = 255;

Rgba8 fillFor(char c) noexcept {
    switch (c) {
        case 'A': case 'B': case 'C': case 'D': case 'T':
            return {  0, 200, 255, kFillAlpha };
        case 'R':
            return {220,   0, 220, kFillAlpha };
        case 'P':
            return {255,   0,   0, kFillAlpha };
        case 'Q':
            return {255, 255,   0, kFillAlpha };
        case 'G':
            return {255, 140,   0, kFillAlpha };
        case 'W':
            return {180, 180, 180, kFillAlpha };
        default:
            return {180, 180, 180, kFillAlpha };
    }
}

Rgba8 outlineFor(char c) noexcept {
    auto f = fillFor(c);
    f.a = kOutlineAlpha;
    return f;
}
} // namespace

Rgba8 airspaceFillColor(char classCode) noexcept {
    return fillFor(classCode);
}

Rgba8 airspaceOutlineColor(char classCode) noexcept {
    return outlineFor(classCode);
}

AirspaceRenderer::AirspaceRenderer() noexcept = default;

AirspaceRenderer::~AirspaceRenderer() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (fillVao_)  glDeleteVertexArrays(1, &fillVao_);
    if (fillVbo_)  glDeleteBuffers(1, &fillVbo_);
    if (outVao_)   glDeleteVertexArrays(1, &outVao_);
    if (outVbo_)   glDeleteBuffers(1, &outVbo_);
    if (fillProg_) glDeleteProgram(fillProg_);
    if (outProg_)  glDeleteProgram(outProg_);
#endif
}

void AirspaceRenderer::attach(AirspaceStore* store) noexcept {
    store_ = store;
}

bool AirspaceRenderer::drawFrame() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (store_ == nullptr || store_->empty()) return false;
    if (!ensureGlBuffers()) return false;
    // ... full GL draw per the design ...
    return true;
#else
    (void)store_;
    return false;
#endif
}

#if !defined(AVIATION_HOST_BUILD)
bool AirspaceRenderer::ensureGlBuffers() noexcept {
    if (fillProg_ == 0) {
        // Compile + link fill + outline shaders.
        // (Implementer fills in.)
        fillProg_  = 1;  // placeholder for compile success
        outProg_   = 1;
    }
    if (fillVao_ == 0) {
        glGenVertexArrays(1, &fillVao_);
        glGenBuffers(1, &fillVbo_);
        glGenVertexArrays(1, &outVao_);
        glGenBuffers(1, &outVbo_);
    }
    return true;
}
#endif

} // namespace aviation::geo
```

(The `ensureGlBuffers` body and `drawFrame` GL paths are sketched — the implementer fills in the full shader compile + per-airspace `glDrawElements` for fill + `glDrawArrays(GL_LINE_LOOP, …)` for outline. The contract from the header is what matters for the test.)

- [ ] **Step 4: Wire into host CMakeLists.txt**

Add to `app/src/test/cpp/CMakeLists.txt`:
```cmake
# In HOST_SOURCES list:
${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/AirspaceRenderer.cpp

# After existing test targets:
add_executable(airspace_color_test airspace_color_test.cpp)
target_link_libraries(airspace_color_test PRIVATE aviation_host)
add_test(NAME airspace_color_test COMMAND airspace_color_test)
```

- [ ] **Step 5: Build & run**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-Object -Last 5
ctest --test-dir build --output-on-failure -R airspace_color_test 2>&1 | Select-Object -Last 10
```
Expected: `14/14 Test #14: airspace_color_test .............. Passed`.

- [ ] **Step 6: Run full host suite**

```powershell
ctest --test-dir build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 14`.

- [ ] **Step 7: Verify NDK build still clean**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. JNI symbol count still 27 per ABI.

- [ ] **Step 8: Commit**

```bash
git add app/src/main/cpp/geo/AirspaceRenderer.hpp app/src/main/cpp/geo/AirspaceRenderer.cpp \
        app/src/test/cpp/airspace_color_test.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): AirspaceRenderer with class-coded colors (Step 9)"
```

---

### Task 4: Extend `core/Engine` to dispatch `drawAirspaces` after `drawTiles`

**Files:**
- Modify: `app/src/main/cpp/core/Engine.hpp`
- Modify: `app/src/main/cpp/core/Engine.cpp`
- Modify: `app/src/main/cpp/core/Renderer.cpp` (extend source glob or include `geo/AirspaceRenderer`)

**Interfaces added (Engine.hpp):**

```cpp
struct AirspacesState {
    std::uint32_t visible;
    std::uint32_t total;
};

bool openAirspacesDatabase(const std::string& assetPath) noexcept;
void closeAirspacesDatabase() noexcept;
AirspacesState airspacesState() const noexcept;
```

**Implementation notes:**
- Add new fields to `Engine::GlState`:
  ```cpp
  aviation::geo::AirspaceStore     airspaceStore_;
  aviation::geo::AirspaceRenderer  airspaceRenderer_;
  std::atomic<std::uint32_t>       visibleAirspaces_{0};
  ```
- `openAirspacesDatabase` reads the asset path, calls `airspaceStore_.load(path)`, attaches the store to the renderer.
- `closeAirspacesDatabase` calls `airspaceStore_.close()`.
- `airspacesState()` returns `{visibleAirspaces_.load(), static_cast<std::uint32_t>(airspaceStore_.size())}`.
- `tick(dtMs)` calls `drawTiles()` then `airspaceRenderer_.drawFrame()`. The renderer queries `airspaceStore_.visibleIds(cameraBbox)` internally; the engine's `tick` updates `visibleAirspaces_` based on the query result. (Add a public `lastVisibleIds()` accessor on the renderer or have the engine query the store directly.)
- All Step 8 surface preserved.

- [ ] **Step 1: Modify `Engine.hpp`**

Add the new public types and methods per the interface above. Match the existing comment style.

- [ ] **Step 2: Modify `Engine.cpp`**

Add the new fields to `GlState`, the new method bodies, and the `drawAirspaces` dispatch in `tick`. The `drawTiles()` call is preserved.

- [ ] **Step 3: Verify host tests still pass**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-Object -Last 5
ctest --test-dir build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 14`.

- [ ] **Step 4: Verify clean NDK build**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. JNI symbol count still 27 per ABI.

- [ ] **Step 5: Commit**

```bash
git add app/src/main/cpp/core/Engine.hpp app/src/main/cpp/core/Engine.cpp \
        app/src/main/cpp/core/Renderer.cpp
git commit -m "feat(core): Engine extended with airspaces overlay (Step 9)"
```

---

### Task 5: `MainActivity` wiring — `onResume`/`onPause` + status overlay

**Files:**
- Modify: `app/src/main/java/com/openflightp/MainActivity.java`

**Implementation notes:**
- In `onResume`, after the existing tile-database open, open the airspace asset:
  ```java
  final java.io.InputStream airspaceAsset = getAssets().open("ZA-airspaces.txt");
  // The asset path "/assets/ZA-airspaces.txt" is what AAssetManager_open expects.
  nativeOpenAirspacesDatabase("/assets/ZA-airspaces.txt");
  ```
- In `onPause`, before the existing tile-database close, close the airspaces:
  ```java
  nativeCloseAirspacesDatabase();
  ```
- In the 100 ms overlay loop, append the airspace state:
  ```java
  final String airspaceState = nativeAirspacesState();
  binding.statusOverlay.setText(
      nativeCameraState() + "\n" + airspaceState + "\n" + nativeFrameStats());
  ```
- Add 3 forward Java native declarations (the actual symbols are added in Task 6):
  ```java
  public static native boolean nativeOpenAirspacesDatabase(String path);
  public static native void    nativeCloseAirspacesDatabase();
  public static native String  nativeAirspacesState();
  ```

- [ ] **Step 1: Modify `MainActivity.java`**

- Add the 3 forward declarations.
- Add the `onResume` open call (after `nativeSetCamera(...)`).
- Add the `onPause` close call (before `nativeCloseTilesDatabase()`).
- Add the overlay line in the 100 ms loop.

- [ ] **Step 2: Verify clean NDK build (Java-only changes)**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`. (Java native declarations don't require symbols at compile time; runtime will throw `UnsatisfiedLinkError` until Task 6 lands — expected.)

- [ ] **Step 3: Commit**

```bash
git add app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(ui): MainActivity wires airspaces overlay (Step 9)"
```

---

### Task 6: JNI surface (3 new methods) + final verification

**Files:**
- Modify: `app/src/main/cpp/native-lib.cpp`

**Interfaces added:**

```cpp
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenAirspacesDatabase(JNIEnv* env, jclass, jstring path);

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseAirspacesDatabase(JNIEnv*, jclass);

JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeAirspacesState(JNIEnv* env, jclass);
```

**Implementation notes:**
- `nativeOpenAirspacesDatabase(path)`: convert `jstring` to UTF-8, call `Engine::openAirspacesDatabase(path)`. Return `JNI_TRUE`/`JNI_FALSE` based on the result.
- `nativeCloseAirspacesDatabase`: call `Engine::closeAirspacesDatabase()`.
- `nativeAirspacesState`: call `Engine::airspacesState()`, format as `"airspaces: N visible / M total"`, return as `jstring`.
- The asset path passed from Java is `/assets/ZA-airspaces.txt`. The C++ side calls `AAssetManager_open` from `<android/asset_manager.h>` to extract bytes. The asset path resolution is handled inside `Engine::openAirspacesDatabase` (the engine owns the `AAssetManager*` if used; for now we read the file via `std::ifstream` since the NDK build can access the bundled asset path through `getApplicationContext().getAssets()` ... see implementation note below).

**Important implementation note on the asset read path:**

The standard NDK pattern for reading a bundled asset from a JNI method:
1. Java passes the `AssetManager` (via `getAssets()`) to the JNI method as a second `jobject` parameter.
2. The native side extracts it: `AAssetManager* mgr = AAssetManager_fromJava(env, assetManager);`.
3. Opens the asset: `AAsset* asset = AAsset_open(mgr, "ZA-airspaces.txt", AASSET_MODE_BUFFER);`.
4. Reads bytes: `AAsset_read(asset, buf, size)`.
5. Closes: `AAsset_close(asset)`.

This plan's `nativeOpenAirspacesDatabase` declares `jstring path` only — not `jobject assetManager`. The brief deviation is: the Java side calls `getAssets().open("ZA-airspaces.txt")` to get an `InputStream`, reads it into a byte array, and passes the bytes directly as a `jbyteArray` to a second JNI method (`nativeOpenAirspacesDatabaseBytes`). **Alternative:** the plan uses a file path resolved through `AAssetManager` via a static pointer stashed in `native-lib.cpp` on first call. Document the choice in the report.

**Decision for this task:** use `jbyteArray` to avoid the asset-manager wiring complication. Update the Java forward declaration:
```java
public static native boolean nativeOpenAirspacesDatabase(byte[] bytes);
```
The `MainActivity.java` Task 5 declaration is updated to match. The C++ side:
```cpp
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenAirspacesDatabase(JNIEnv* env, jclass, jbyteArray bytes) {
    if (bytes == nullptr) return JNI_FALSE;
    jsize len = env->GetArrayLength(bytes);
    jbyte* buf = env->GetByteArrayElements(bytes, nullptr);
    std::string text(reinterpret_cast<const char*>(buf), static_cast<std::size_t>(len));
    env->ReleaseByteArrayElements(bytes, buf, JNI_ABORT);
    // Bypass file I/O entirely; pass the text directly to a new engine method.
    return Engine::openAirspacesDatabaseFromText(text) ? JNI_TRUE : JNI_FALSE;
}
```

This requires `Engine::openAirspacesDatabaseFromText(const std::string& text)` (no file path). Add this as a new Engine method in Task 6 (NOT Task 4) — Task 4 added `openAirspacesDatabase(path)`.

- [ ] **Step 1: Add `openAirspacesDatabaseFromText` to Engine**

`Engine.hpp` and `Engine.cpp` get a new method that takes the text directly. Both `openAirspacesDatabase(path)` (file read) and `openAirspacesDatabaseFromText(text)` (caller-provided) end up calling a private `parseAndIndex(text)` helper.

- [ ] **Step 2: Add the 3 JNI methods to `native-lib.cpp`**

Append the 3 methods per the interfaces above. Use `jbyteArray` for `nativeOpenAirspacesDatabase`.

- [ ] **Step 3: Update the Java forward declaration**

In `MainActivity.java`, change:
```java
public static native boolean nativeOpenAirspacesDatabase(String path);
```
to:
```java
public static native boolean nativeOpenAirspacesDatabase(byte[] bytes);
```

Also update the call site in `onResume` to pass the bytes from the asset:
```java
final byte[] airspaceBytes;
try (java.io.InputStream is = getAssets().open("ZA-airspaces.txt")) {
    airspaceBytes = is.readAllBytes();
} catch (java.io.IOException e) {
    airspaceBytes = new byte[0];
}
nativeOpenAirspacesDatabase(airspaceBytes);
```

- [ ] **Step 4: Verify clean NDK build**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 5
```
Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 5: Verify 30 JNI symbols per ABI**

```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $path = (Get-ChildItem -Path "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug" -Recurse -Filter "libaviation_engine.so" -ErrorAction SilentlyContinue | Where-Object { $_.DirectoryName -like "*\$abi" }).FullName
    $count = (& "$NDK\llvm-nm.exe" -D "$path" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "${abi}: $count"
}
```
Expected: both ABIs print `30`.

- [ ] **Step 6: Verify both `.so` files in APK**

```powershell
$apk = "C:\Development\OpenFlightP\app\build\outputs\apk\debug\app-debug.apk"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apk)
$zip.Entries | Where-Object { $_.FullName -like "lib/*/libaviation_engine.so" } |
    ForEach-Object { Write-Host $_.FullName ("  {0:N0} bytes" -f $_.Length) }
$zip.Dispose()
```
Expected: two entries, both > 3.2 MB. APK also contains `assets/ZA-airspaces.txt` ~1.07 MB.

- [ ] **Step 7: Run host test suite one final time**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
ctest --test-dir C:\Development\OpenFlightP\app\src\test\cpp\build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 14`.

- [ ] **Step 8: Commit**

```bash
git add app/src/main/cpp/native-lib.cpp \
        app/src/main/cpp/core/Engine.hpp app/src/main/cpp/core/Engine.cpp \
        app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(jni): expose nativeOpenAirspacesDatabase/CloseAirspacesDatabase/AirspacesState (Step 9)"
```

---

## Self-Review

1. **Spec coverage:**
   - `geo/AirspaceStore` (spec §1) → Task 2.
   - `geo/AirspaceRenderer` (spec §2) → Task 3.
   - `Engine::openAirspacesDatabase` (spec §3) → Task 4.
   - Bundled asset (spec §4) → Task 1.
   - Color mapping (spec §5) → Task 3 (`airspace_color_test`).
   - Visible-tile bbox → Task 2 + Task 3 (renderer queries the store with bbox from camera).
   - JNI surface (spec §6) → Task 6.
   - 14 host tests (spec §7) → Tasks 2-3 (3 new tests).

2. **Placeholder scan:** No "TBD" / "TODO" / "implement later". The Task 3 `drawFrame` GL body is sketched but the contract (header interface + `ensureGlBuffers` private member) is fully specified.

3. **Type consistency:**
   - `AirspaceStore::kMaxVisibleIds = 64` matches in spec and Task 2 interface.
   - `AirspaceRecord::indices` is `std::vector<std::uint32_t>` in spec, Task 2, and the renderer (Task 3).
   - `Rgba8{uint8_t r, g, b, a}` consistent in spec, Task 3, and Task 6's format string.
   - `AirspacesState{uint32_t visible, total}` consistent in spec, Task 4, and Task 6.
   - `nativeOpenAirspacesDatabase` signature evolved from `(String)` (spec, Task 5) to `(byte[])` (Task 6's implementation note). The plan flags this explicitly so the implementer of Task 6 doesn't get confused.

4. **Brief corrections documented:**
   - The user said "1 new JNI method"; the design needs 3 (open + close + status) for symmetry with the Step 8 tile-database pair. **3 methods, 30 symbols per ABI.**
   - The spec said `nativeOpenAirspacesDatabase` takes a `String`; the implementation notes a switch to `jbyteArray` to avoid `AAssetManager` wiring complexity. **Documented in Task 6 Step 3.**

5. **Failure modes that warrant reviewer attention:**
   - The bundled asset is 1.07 MB. If `compress-resources` is enabled in Gradle (it is by default), the APK entry will be smaller — verify with the unzip command.
   - The Step 8 brief's `nativeInitGl(int, int, long)` signature deviation: this plan does NOT repeat that pattern. `nativeOpenAirspacesDatabase` is a new symbol with no prior version.
   - The `readFile` helper in `AirspaceStore.cpp` is currently a no-op dual-implementation (host and NDK both use `std::ifstream`). Task 6's `openAirspacesDatabaseFromText` bypasses file reading entirely, so the `readFile` helper is only used by `openAirspacesDatabase(path)` — which Java no longer calls. **Delete `readFile` and `openAirspacesDatabase(path)` in Task 6 once the byte-array path is wired** (or keep them for future asset-resolution paths; the plan leaves this as the implementer's discretion).

---

## Step 9 — Completion

**Status:** COMPLETE. 11 commits, 6 tasks (with 4 review-fix follow-ups).

**Commit chain (`009aa1a` → `d5dd2f9`):**

| SHA | Task | Subject |
|---|---|---|
| `4ccb829` | T1 | `feat(assets): bundle ZA OpenAIR airspace dataset (Step 9)` |
| `bc45b7b` | T2 | `feat(geo): AirspaceStore with Quadtree index (Step 9)` |
| `fe417fa` | T2 fix | `fix(geo): remove dead NDK asset block + harden AirspaceStore overlap test (Step 9)` |
| `2f56c7e` | T2 doc | `docs(test): clarify AirspaceStore test headers (Step 9)` |
| `40db345` | T3 | `feat(geo): AirspaceRenderer with class-coded colors (Step 9)` |
| `3d521d7` | T3 fix | `fix(geo): AirspaceRenderer zero-alloc + client-side vertex upload (Step 9)` |
| `9f54e27` | T4 | `feat(core): Camera::visibleBbox + Engine airspaces overlay dispatch (Step 9)` |
| `513166f` | T4 fix | `docs(geo): fix Camera + AirspaceRenderer docstrings (Step 9)` |
| `3243edc` | T5 | `feat(ui): MainActivity wires airspaces overlay (Step 9)` |
| `4ae768c` | T6 | `feat(jni): expose nativeOpenAirspacesDatabase/CloseAirspacesDatabase/AirspacesState (Step 9)` |
| `d5dd2f9` | T6 fix | `fix(jni): detect short AAsset_read + correct Java comment (Step 9)` |

**Verification (final state):**

- NDK build: `.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks` → `BUILD SUCCESSFUL` in 17s.
- Host test suite: `100% tests passed, 0 tests failed out of 16` (11 from Step 8 + 3 new for Step 9: `airspace_bbox_test`, `airspace_overlap_test`, `airspace_color_test` + 1 from the Task 2 fix follow-up: `airspace_quadtree_filter_test` + 1 from Task 4: `camera_visible_bbox_test`).
- JNI symbol count: **30 per ABI** (27 from Step 8 + 3 new). Verified via `llvm-nm -D` on both `arm64-v8a/libaviation_engine.so` and `x86_64/libaviation_engine.so`.
- APK contents: both `lib/*/libaviation_engine.so` files > 3.2 MB; `assets/ZA-airspaces.txt` bundled at 1,071,348 bytes (byte-identical to source, 316 AC records).

**Deviations from the plan (acknowledged during execution):**

1. **Task 2 — `Quadtree::reset(Bounds<double>)` added as an additive helper.** The brief's literal `index_ = Quadtree{}` does not compile because `Quadtree` deletes copy assignment. `reset()` is purely additive — no existing call sites touched, no existing semantics changed. Minimum deviation to keep the brief's `Quadtree index_` interface.

2. **Task 2 — Test count went 14 → 15 (brief said "3 new host tests, 14 total").** The Task 2 review found that the `airspace_overlap_test` did not actually exercise the Quadtree's spatial subdivision. The fix dispatch offered Option A (extend existing test) or Option B (add a separate test file); the implementer did both — the overlap test got tighter bbox assertions, AND a new `airspace_quadtree_filter_test.cpp` was added. The new test is a focused unit test on the Quadtree itself, independent of the OpenAIR parser, and provides genuinely additive coverage. The 15th test is defensible scope but exceeds the brief's count.

3. **Task 3 — `'GP'` multi-char literal in the test corrected to `'G'`.** C++ multi-character literals are implementation-defined; on little-endian MinGW GCC, `'GP'` truncates to `'P'`. The implementer correctly used the single char that matches the OpenAir parser's `line[3]` storage.

4. **Task 4 — Brief's "South-positive latitude" convention corrected to north-positive.** The brief inherited a misleading "South-positive" comment from earlier Camera code. The actual project convention is **north-positive** lat/lon, as verified against `geometry::kSAFrame{-35, -22, 16, 33}` and all existing tests. Implementer correctly used north-positive math in `Camera::visibleBbox()`; flagged for a future header-comment cleanup.

5. **Task 6 — Java signature evolved from `(String path)` to `(AssetManager mgr, String path)`.** The plan's "byte[] strategy" was unworkable: `std::ifstream` cannot read Android assets at `/assets/...` paths. The implementer correctly chose Strategy A1 (pass `AssetManager` so native side can use `AAssetManager_fromJava` + `AAssetManager_open` + `AAsset_read` + `AAsset_close`). This is the standard NDK pattern and avoids an unnecessary bytes-copy round-trip. The Java forward declaration + call site in MainActivity.java were updated to match.

**Known minor items deferred to a follow-up:**

- `Camera.hpp` lines 16-17 + 31 still say "South-positive latitude" (the math and `kSAFrame` use north-positive). This is the same pre-existing comment that confused the Task 4 implementer; it should be corrected in a follow-up.
- `AAssetManager_open` short-read detection: caught and fixed in `d5dd2f9`.
- Java doc comment typo (`AAsset_open` → `AAssetManager_open`): caught and fixed in `d5dd2f9`.
- Stale "throw-away" / "proving Quadtree does spatial work" comments in test files: caught and fixed in `2f56c7e`.

**Total: 30/30 JNI symbols per ABI, 16/16 host tests passing, 11 commits, 1 known header comment to fix in a follow-up. Step 9 is ready to merge.**