# Step 9: Airspaces Overlay on Tile Map — Design

> **For agentic workers:** This is the design document for Step 9 of OpenFlightP. Read this first; the implementation plan derives from it. Use superpowers:brainstorming or superpowers:writing-plans to proceed.

**Goal:** Render colored airspaces (parsed from a bundled OpenAIR text file) as an overlay on top of the Step 8 visible tile map. After this step, the user sees the basemap tiles + South African airspace polygons + a status overlay showing the visible/total airspace counts.

**Architecture:** At engine startup, the bundled OpenAIR asset is parsed once, every airspace is triangulated once, and a Quadtree spatial index is built over the airspaces' bounding boxes. Each frame, after the tile draw, the engine queries the Quadtree with the visible-tile bbox, deduplicates, and issues one `glDrawElements` per visible airspace (fill) + one per visible airspace (outline). Both fills and outlines use class-coded RGBA colors.

**Tech Stack:** Reuses existing code: `parser/OpenAirParser` (Step 3), `parser/AirspaceTypes` (Step 3), `geometry/Tessellator` (Step 4), `geometry/Quadtree` (Step 3), `geometry/WebMercator` (Step 4). New code: `geo/AirspaceStore`, `geo/AirspaceRenderer`. New asset: `app/src/main/assets/ZA-airspaces.txt` (bundled 316-record SA dataset).

**Out of scope (deferred):** altitude filtering (camera has no altitude), tap-to-select info popup, user-supplied OpenAIR file picker, obstacles (Step 10), terrain (Step 11), aircraft track-up (Step 12+).

## Global constraints (apply to every task)

- **C++20** with `-fno-exceptions -fno-rtti`. NO `try` / `catch` / `throw` / `dynamic_cast` in any new engine code.
- **DO-178C DAL D style:** every loop has a hard upper bound, every pool is pre-allocated, the per-frame draw path performs zero heap allocations.
- **Coordinate convention:** South-positive lat, East-positive lon. The Quadtree frame is `lat ∈ [-35, -22]`, `lon ∈ [16, 33]` (existing `kSAFrame` from `geometry/Quadtree.hpp`).
- **NDK r27 (27.0.12077973)**, target ABIs `arm64-v8a` + `x86_64`.
- **Host-build isolation:** `AVIATION_HOST_BUILD=1` gates GL code in the new `geo/AirspaceRenderer.cpp`.
- **Build invocation:** `.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks` (mandatory for picking up new sources).
- **Test framework:** existing CHECK-macro pattern; no GoogleTest, no Catch2.
- **Naming:** `Java_com_openflightp_MainActivity_nativeXxx` (camelCase after `native`).

## File structure

| Path | Responsibility | New / Modify |
|---|---|---|
| `app/src/main/cpp/geo/AirspaceStore.{hpp,cpp}` | Parse + tessellate + Quadtree-index bundled airspaces; query visible ids | **New** |
| `app/src/main/cpp/geo/AirspaceRenderer.{hpp,cpp}` | GL-gated batched draw of visible airspaces (fill + outline) | **New** |
| `app/src/main/assets/ZA-airspaces.txt` | Bundled full SA OpenAIR dataset (316 records, ~1 MB) | **New** |
| `app/src/main/cpp/core/Engine.{hpp,cpp}` | Add `openAirspacesDatabase`, `closeAirspacesDatabase`, `airspacesState` methods + `AirspaceStore`/`AirspaceRenderer` members in `GlState` | Modify |
| `app/src/main/cpp/native-lib.cpp` | Add `nativeOpenAirspacesDatabase` + `nativeCloseAirspacesDatabase` + `nativeAirspacesState` | Modify |
| `app/src/main/cpp/CMakeLists.txt` | Add `geo/AirspaceStore.cpp`, `geo/AirspaceRenderer.cpp` to engine glob; ensure `-landroid` is linked for `AAssetManager` | Modify |
| `app/src/main/java/com/openflightp/MainActivity.java` | `onResume` calls `nativeOpenAirspacesDatabase(assetPath)`; `onPause` calls `nativeCloseAirspacesDatabase()`; status overlay shows "airspaces: N visible / M total" from `nativeAirspacesState()` | Modify |
| `app/src/test/cpp/airspace_bbox_test.cpp` | Quadtree insert + bbox query correctness | **New** |
| `app/src/test/cpp/airspace_overlap_test.cpp` | `AirspaceStore::visibleIds(cameraBbox)` correctness | **New** |
| `app/src/test/cpp/airspace_color_test.cpp` | Class → RGBA mapping | **New** |
| `app/src/test/cpp/CMakeLists.txt` | Add 3 new tests + `geo/AirspaceStore.cpp` to `HOST_SOURCES` | Modify |

## Public interfaces

```cpp
// app/src/main/cpp/geo/AirspaceStore.hpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "geometry/Quadtree.hpp"
#include "geometry/Tessellator.hpp"
#include "parser/AirspaceTypes.hpp"

namespace aviation::geo {

struct AirspaceRecord {
    aviation::parser::Airspace           airspace;     // parsed fields
    std::vector<std::uint32_t>           indices;      // pre-tessellated
    aviation::geometry::Bounds<double>   bbox;         // for Quadtree
};

class AirspaceStore {
public:
    // Open bundled asset path, parse, tessellate, build index.
    // Returns false on parse error or empty dataset.
    bool load(const std::string& path) noexcept;

    // Drop everything (called from onPause).
    void close() noexcept;

    // Quadtree query: returns the ids of airspaces whose bbox intersects
    // `range`. Output is bounded to 64 ids per query (visible-tile bbox
    // is small; 64 is comfortable headroom for the 4x4 tile grid).
    void visibleIds(const aviation::geometry::Bounds<double>& range,
                    std::vector<std::uint32_t>& out) const noexcept;

    // Direct accessors (no copy).
    const AirspaceRecord&              record(std::uint32_t id) const noexcept;
    std::size_t                        size()  const noexcept;
    bool                               empty() const noexcept { return size_ == 0; }

    static constexpr std::size_t kMaxVisibleIds = 64;

private:
    std::vector<AirspaceRecord>           records_;
    aviation::geometry::Quadtree          index_;
    std::size_t                          size_ = 0;
};

} // namespace aviation::geo
```

```cpp
// app/src/main/cpp/geo/AirspaceRenderer.hpp
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

#include "geo/AirspaceStore.hpp"

namespace aviation::geo {

struct Rgba8 { std::uint8_t r, g, b, a; };

// Class → RGBA mapping (ICAO Annex 4 inspired).
Rgba8 airspaceFillColor(char classCode) noexcept;
Rgba8 airspaceOutlineColor(char classCode) noexcept;

class AirspaceRenderer {
public:
    AirspaceRenderer() noexcept;
    ~AirspaceRenderer() noexcept;

    AirspaceRenderer(const AirspaceRenderer&)            = delete;
    AirspaceRenderer& operator=(const AirspaceRenderer&) = delete;

    // Bind (do not own) the store. Call before drawFrame.
    void attach(AirspaceStore* store) noexcept;

    // One-frame draw. Calls Quadtree query, then per-airspace
    // glDrawElements (fill + outline). Returns true on success.
    // On host: returns false (no real GL).
    bool drawFrame() noexcept;

private:
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlBuffers() noexcept;
#endif
    AirspaceStore*       store_ = nullptr;
    std::uint32_t        fillVao_   = 0;
    std::uint32_t        fillVbo_   = 0;
    std::uint32_t        outlineVao_ = 0;
    std::uint32_t        outlineVbo_ = 0;
    std::uint32_t        fillProg_   = 0;
    std::uint32_t        outlineProg_ = 0;
};

} // namespace aviation::geo
```

```cpp
// Engine.hpp additions (Step 9):
struct AirspacesState {
    std::uint32_t visible;
    std::uint32_t total;
};

bool  openAirspacesDatabase(const std::string& path) noexcept;
void  closeAirspacesDatabase() noexcept;
AirspacesState airspacesState() const noexcept;   // visible/total
```

```cpp
// native-lib.cpp additions (Step 9):
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenAirspacesDatabase(JNIEnv* env, jclass, jstring path);

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseAirspacesDatabase(JNIEnv*, jclass);

JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeAirspacesState(JNIEnv* env, jclass);
```

## Color mapping

| Class code | Class name | Fill RGBA (alpha 0.25 = 64) | Outline RGBA (alpha 1.0) |
|---|---|---|---|
| `'A'`–`'D'` | CTA / Control Zone (controlled) | `(0, 200, 255, 64)` cyan | `(0, 200, 255, 255)` |
| `'CTR'` | Control Zone | `(0, 200, 255, 64)` cyan | `(0, 200, 255, 255)` |
| `'R'` | Restricted | `(220, 0, 220, 64)` magenta | `(220, 0, 220, 255)` |
| `'P'` | Prohibited | `(255, 0, 0, 64)` red | `(255, 0, 0, 255)` |
| `'Q'` | Danger | `(255, 255, 0, 64)` yellow | `(255, 255, 0, 255)` |
| `'GP'` | Glider Prohibited | `(255, 140, 0, 64)` orange | `(255, 140, 0, 255)` |
| `'W'` | Warning | `(180, 180, 180, 64)` grey | `(180, 180, 180, 255)` |
| any other | default | `(180, 180, 180, 64)` grey | `(180, 180, 180, 255)` |

## Asset: bundled OpenAIR

- **Source:** `Mil Flight Mission Planner/openair_fa/openair_fa/embedded/fa.seeyou.openair.txt` (1.07 MB, 316 records).
- **Destination:** `app/src/main/assets/ZA-airspaces.txt`.
- **License:** Open-data-commons (per file header); included unmodified.
- **Load mechanism:** Java passes `context.getAssets().open("ZA-airspaces.txt")` as an `InputStream`, but we use a simpler path: the JNI method `nativeOpenAirspacesDatabase` takes a Java `String` path and uses `AAssetManager_open` from `<android_asset_manager.h>` to read bytes. The asset path is `/assets/ZA-airspaces.txt` (AAssetManager expects paths relative to the assets root).

## Visible-tile bbox computation

The engine's `Camera` already exposes the visible tile set. To compute the visible lat/lon bbox:

```cpp
// aviation::geo::Camera::visibleBbox()
Bounds<double> Camera::visibleBbox() const noexcept {
    // For each visible tile (from visibleTiles), compute the lat/lon
    // bounds of the tile, then union into a single bbox.
    std::array<TileKey, 16> tiles;
    std::size_t n = 0;
    visibleTiles(tiles, n);
    Bounds<double> b{+90, -90, +180, -180};
    if (n == 0) return b;
    for (std::size_t i = 0; i < n; ++i) {
        const auto [minLat, minLon] = tileLatLon(tiles[i].z, tiles[i].x, tiles[i].y + 1); // top-left
        const auto [maxLat, maxLon] = tileLatLon(tiles[i].z, tiles[i].x + 1, tiles[i].y); // bottom-right
        b.minLat = std::min(b.minLat, minLat);
        b.maxLat = std::max(b.maxLat, maxLat);
        b.minLon = std::min(b.minLon, minLon);
        b.maxLon = std::max(b.maxLon, maxLon);
    }
    return b;
}
```

Where `tileLatLon(z, x, y)` is the slippy inverse projection. The Y-flip applied in `visibleTiles` is handled inside `tileLatLon`.

## Test plan (3 new host tests, 14 total)

1. **`airspace_bbox_test`** — construct 100 synthetic airspaces with known bboxes across the SA frame, insert into `AirspaceStore`, query tight bbox that intersects ~10 of them, assert exactly those 10 ids are returned.
2. **`airspace_overlap_test`** — load a small in-memory OpenAIR snippet (5 airspaces), build `AirspaceStore`, query with a `Camera` at FAGC zoom 11, assert `visibleIds` returns the expected subset (the ones whose bbox intersects the visible tiles).
3. **`airspace_color_test`** — assert `airspaceFillColor('R')` returns `(220, 0, 220, 64)`, `airspaceFillColor('P')` returns `(255, 0, 0, 64)`, etc., for all 8 class codes; assert unknown codes default to grey.

## JNI symbol count

- **Before Step 9:** 27 per ABI (Step 8).
- **After Step 9:** **30 per ABI** (+3: `nativeOpenAirspacesDatabase`, `nativeCloseAirspacesDatabase`, `nativeAirspacesState`).
- The brainstorming session's user said "1 new JNI method" but the design needs 3 for symmetry with `nativeOpenTilesDatabase`/`nativeCloseTilesDatabase` plus a status-overlay getter. The implementation plan records this brief deviation explicitly.

## Verification gates

- `.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks` → `BUILD SUCCESSFUL`.
- `llvm-nm -D` on both `libaviation_engine.so` files: **30** `Java_com_openflightp` symbols each.
- APK contains both `.so` files > 3.2 MB (modest growth from 3.3 MB due to new geo types; tessellator + Quadtree symbols already linked from Step 3/4).
- Host suite: `100% tests passed, 0 tests failed out of 14` (11 from Step 8 + 3 new).
- Emulator install + pan across the SA region: airspace polygons visible with the correct colors; status overlay shows e.g. `airspaces: 4 visible / 316 total`.

## Risk notes

- **Asset size:** 1.07 MB adds ~1 MB to the APK. Acceptable for a helicopter ops app (the MBTiles in Step 8 is similar size).
- **Parse + tessellate cost at startup:** 316 polygons × earcut ≈ <500 ms total on a mid-tier Android device. One-shot at `initGl`; the GL thread is not blocked (we can do this before `initGl` actually finishes GL setup, or in a future Step add an async loader — out of scope here).
- **Frame budget:** visible-tile bbox is ~4x4 tiles (~lat 1°, lon 1° around FAGC); Quadtree query returns a small subset; one `glDrawElements` per visible airspace for fill + one for outline. ~30–100 draw calls per frame worst case, all batched into pre-allocated VBOs.

## Task decomposition preview

The implementation plan (separate doc) will break this into ~6 tasks:

1. Bundle the OpenAIR asset + add a CMake copy step.
2. `geo/AirspaceStore.{hpp,cpp}` + `airspace_bbox_test` + `airspace_overlap_test` (host-build, no GL).
3. `geo/AirspaceRenderer.{hpp,cpp}` + `airspace_color_test` (GL-gated; the test exercises only the color mapping).
4. Extend `core/Engine` + `core/Renderer` to dispatch `drawAirspaces()` after `drawTiles()`.
5. `MainActivity.java` onResume/onPause wiring + status overlay.
6. JNI surface (`+3` methods) + final verification (30 symbols/ABI, 14/14 host tests, emulator install).

The plan's `## Step 9 — Completion` section will record deviations from this spec the same way Step 8's plan did.
