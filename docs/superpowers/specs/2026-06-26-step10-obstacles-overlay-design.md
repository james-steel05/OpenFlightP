# Step 10: Obstacles Overlay on Tile Map — Design

> **For agentic workers:** This is the design document for Step 10 of OpenFlightP. Read this first; the implementation plan derives from it. Use superpowers:brainstorming or superpowers:writing-plans to proceed.

**Goal:** Render the SACAA obstacle dataset (already parsed by Step 3 and indexed by Step 3's `nativeLoadObstacles`) as a visible layer on the existing tile+airspace map. Each obstacle is shown as a small type-colored dot at all useful zooms, and additionally an ID label is drawn at zoom ≥ 11. The status overlay grows from 3 lines to 4 to show obstacle visibility alongside airspaces.

**Architecture:** At engine startup the bundled SACAA CSV asset is parsed once via the existing `parser::ObstacleParser`, each row is inserted into the existing global Quadtree (matching `nativeLoadObstacles` behavior), and the obstacle-renderer queries that Quadtree per-frame with `Camera::visibleBbox()`. The renderer zooms-adaptively culls, applies a hard cap of `kMaxVisibleObstacles=512`, and draws one colored dot per visible obstacle plus a label (zoom ≥ 11) via a pre-baked 16×16 bitmap font atlas. Labels are drawn with the same `Renderer` + `VertexBuffer` primitives the airspaces overlay uses, with a single 256×256 atlas texture uploaded once.

**Tech Stack:** Reuses `parser/ObstacleParser` (Step 3), `parser/ObstacleTypes` (Step 3), `geometry/Quadtree` (Step 3), `geo/Camera::visibleBbox` (Step 9), `core/Renderer` (Step 7), `core/VertexBuffer` (Step 7). New code: `geo/ObstacleStore`, `geo/ObstacleLabelAtlas`, `geo/ObstacleRenderer`. New asset: `app/src/main/assets/ZA-obstacles.csv` (2000-row SACAA subset, ~150 KB).

**Out of scope (deferred):** height heat-ramp color (Step 10 uses type-coded colors per user choice), FreeType dynamic text, terrain/HGT rendering (Step 11+), obstacle selection / tap-to-detail popup, vertical-bar / tower visualization, dynamic resize of the bundled asset at runtime.

## Global constraints (apply to every task)

- **C++20** with `-fno-exceptions -fno-rtti`. NO `try` / `catch` / `throw` / `dynamic_cast` in any new engine code.
- **DO-178C DAL D style:** every loop has a hard upper bound, every pool is pre-allocated, the per-frame draw path performs zero heap allocations.
- **Coordinate convention:** north-positive lat, East-positive lon. The Quadtree frame is `lat ∈ [-35, -22]`, `lon ∈ [16, 33]` (existing `kSAFrame` from `geometry/Quadtree.hpp`).
- **NDK r27 (27.0.12077973)**, target ABIs `arm64-v8a` + `x86_64`.
- **Host-build isolation:** `AVIATION_HOST_BUILD=1` gates GL code in the new `geo/ObstacleRenderer.cpp` and `geo/ObstacleLabelAtlas.cpp`.
- **Build invocation:** `.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks` (mandatory for picking up new sources).
- **Test framework:** existing CHECK-macro pattern; no GoogleTest, no Catch2.
- **Naming:** `Java_com_openflightp_MainActivity_nativeXxx` (camelCase after `native`).

## File structure

| Path | Responsibility | New / Modify |
|---|---|---|
| `app/src/main/assets/ZA-obstacles.csv` | Bundled SACAA obstacle file (39,942 rows, ~3 MB compressed) | **New** |
| `app/src/main/cpp/geo/ObstacleStore.{hpp,cpp}` | Parse CSV → typed records → Quadtree (delegates to existing global Quadtree); type→color map | **New** |
| `app/src/main/cpp/geo/ObstacleLabelAtlas.{hpp,cpp}` | Pre-baked 16×16 ASCII glyph bitmap; uploads 256×256 atlas texture on `init()` | **New** |
| `app/src/main/cpp/geo/ObstacleRenderer.{hpp,cpp}` | Per-frame `drawFrame(camera)` — zoom-adaptive cull + dots + labels; zero-alloc | **New** |
| `app/src/main/cpp/core/Engine.{hpp,cpp}` | Add `openObstaclesDatabase(text)`, `closeObstaclesDatabase()`, `obstaclesState()` methods + `ObstacleRenderer` / `visibleObstacles_` members in `GlState`; `tick()` adds the obstacle overlay draw call | Modify |
| `app/src/main/cpp/native-lib.cpp` | Add `nativeOpenObstaclesDatabase(AssetManager, String)`, `nativeCloseObstaclesDatabase()`, `nativeObstaclesState()` | Modify |
| `app/src/main/cpp/CMakeLists.txt` | Add `geo/ObstacleStore.cpp`, `geo/ObstacleLabelAtlas.cpp`, `geo/ObstacleRenderer.cpp` to engine glob | Modify |
| `app/src/main/java/com/openflightp/MainActivity.java` | `onResume` opens the obstacle CSV after airspaces; `onPause` closes it; status overlay grows from 3 to 4 lines (`obst:`) | Modify |
| `app/src/test/cpp/obstacle_bbox_test.cpp` | `ObstacleStore::visibleIds` correctness | **New** |
| `app/src/test/cpp/obstacle_color_test.cpp` | Type→color mapping | **New** |
| `app/src/test/cpp/obstacle_label_atlas_test.cpp` | Glyph count, dimensions, decode of known-good CAA IDs | **New** |
| `app/src/test/cpp/CMakeLists.txt` | Add 3 new test targets + 3 new geo/ sources to `HOST_SOURCES` | Modify |

## Public interfaces

```cpp
// app/src/main/cpp/geo/ObstacleStore.hpp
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
// Unknown types return the white default.
Rgba8 obstacleColor(const std::string& type) noexcept;

class ObstacleStore {
public:
    ObstacleStore() = default;
    ~ObstacleStore() = default;

    ObstacleStore(const ObstacleStore&)            = delete;
    ObstacleStore& operator=(const ObstacleStore&) = delete;

    // Parse + Quadtree-index the supplied CSV text. Returns false
    // on empty dataset (the renderer treats empty as "skip overlay").
    bool loadFromText(const std::string& csv) noexcept;

    // Drop everything (called from onPause).
    void close() noexcept;

    // Quadtree query: ids of obstacles whose bbox intersects `range`.
    // Output is bounded to kMaxVisibleObstacles=512 per query.
    void visibleIds(const aviation::geometry::Bounds<double>& range,
                    std::vector<std::uint32_t>& out) const noexcept;

    // Direct accessors (no copy).
    const aviation::parser::Obstacle& record(std::uint32_t id) const noexcept;
    std::size_t                       size()  const noexcept;
    bool                              empty() const noexcept { return records_.empty(); }

    static constexpr std::size_t kMaxVisibleObstacles = 512;

private:
    std::vector<aviation::parser::Obstacle> records_{};
    aviation::geometry::Quadtree            index_{};
};

} // namespace aviation::geo
```

```cpp
// app/src/main/cpp/geo/ObstacleLabelAtlas.hpp
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace aviation::geo {

class ObstacleLabelAtlas {
public:
    // 0-9 (10) + A-Z (26) + _ - . space (4) = 40 glyphs.
    static constexpr std::size_t kNumGlyphs     = 40;
    static constexpr std::size_t kGlyphSizePx   = 16;
    static constexpr std::size_t kAtlasSizePx   = 256;     // 16x16 glyph grid
    static constexpr std::size_t kMaxLabelChars = 24;

    // Build the atlas texture. Idempotent; safe to call once at
    // attach-time. NDK only; returns false on host.
    bool init() noexcept;

    // Returns the byte offset (0..kNumGlyphs-1) for the first matching
    // glyph, or 0xFF on no match. Exposed for the host test.
    static std::uint8_t glyphIndex(char c) noexcept;

    // Returns true on host: the per-glyph metadata is host-buildable.
    bool isReady() const noexcept { return ready_; }

private:
#if !defined(AVIATION_HOST_BUILD)
    std::uint32_t textureId_ = 0;
    std::uint32_t programId_ = 0;
    std::int32_t  colorLoc_  = -2;
    std::int32_t  samplerLoc_ = -2;
#endif
    bool ready_ = false;
};

} // namespace aviation::geo
```

```cpp
// app/src/main/cpp/geo/ObstacleRenderer.hpp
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

    // One-frame draw. Returns true on success; on host: returns true
    // (no real GL, but the cull/cap logic runs and updates
    // lastVisibleCount_).
    bool drawFrame(const Camera& camera) noexcept;

    // GL-thread-only. Read on the same thread that called drawFrame().
    std::uint32_t lastVisibleCount() const noexcept { return lastVisibleCount_; }

private:
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlBuffers() noexcept;
#endif

    ObstacleStore*       store_            = nullptr;
    ObstacleLabelAtlas   atlas_{};
    std::uint32_t        lastVisibleCount_ = 0;
    std::vector<std::uint32_t> ids_;   // reserved to kMaxVisibleObstacles
};

} // namespace aviation::geo
```

```cpp
// Engine.hpp additions (Step 10):
struct ObstaclesState {
    std::uint32_t visible;
    std::uint32_t total;
};

bool            openObstaclesDatabaseFromText(const std::string& text) noexcept;
void            closeObstaclesDatabase() noexcept;
ObstaclesState  obstaclesState() const noexcept;
```

```cpp
// native-lib.cpp additions (Step 10):
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenObstaclesDatabase(
    JNIEnv* env, jclass, jobject assetManager, jstring path);

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseObstaclesDatabase(JNIEnv*, jclass);

JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeObstaclesState(JNIEnv* env, jclass);
```

## Color mapping (type-coded per user choice, case-insensitive substring matching)

Substring match is **case-insensitive** and **trailing-whitespace-tolerant** to handle the 170+ distinct SACAA type strings (e.g. `Tower (Lattice)`, `Mast / Pole`, `TREE TOWER`). The first matching key wins, in the order listed below (so `Wind Turbine` matches `wind` before `turbine`, but a `Wind Mast` would match `wind` → wind_turbine color, not mast color — that's an acceptable trade-off for ~85% coverage).

| Order | Key substring | Fill RGBA |
|---|---|---|
| 1 | `tower` | `(220, 0, 220, 255)` magenta |
| 2 | `monopole` | `(255, 160, 0, 255)` amber |
| 3 | `wind` | `(0, 255, 100, 255)` green |
| 4 | `antenna` | `(0, 200, 255, 255)` cyan |
| 5 | `mast` | `(255, 80, 0, 255)` orange |
| 6 | `pole` | `(180, 180, 180, 255)` grey |
| 7 | `chimney` | `(120, 80, 40, 255)` brown |
| 8 | `building` | `(100, 100, 100, 255)` dark grey |
| 9 | `pylon` / `power` / `transmission` | `(255, 255, 0, 255)` yellow |
| 10 | any other (incl. empty, "other", "tree", "crane", "solar") | `(255, 255, 255, 255)` white |

Implementation note: `obstacleColor(const std::string& type)` lowercases the input, trims trailing whitespace, and walks the 10-entry ordered table checking `type.find(key) != std::string::npos`. The host test exercises the substring precedence (e.g. a type of `"Wind Mast"` returns wind_turbine color because `wind` is checked before `mast`).

## Zoom-adaptive behavior

| Zoom range | Behavior |
|---|---|
| `zoom < 8` | Skip entire overlay; `lastVisibleCount_ = 0` |
| `8 ≤ zoom < 11` | Draw dots only; no labels |
| `zoom ≥ 11` | Draw dots + labels (label = obstacle `CAA_ID`, 6 px above dot) |

`kMaxVisibleObstacles = 512` is enforced as a hard cap regardless of zoom — the renderer takes the first 512 ids returned by the Quadtree query and silently drops the rest.

## Asset: bundled obstacle CSV

- **Source:** `Mil Flight Mission Planner/SOF_20260611.csv` (39,942 rows, 10.6 MB raw) — the official SACAA export the user provided.
- **Bundled path:** `app/src/main/assets/ZA-obstacles.csv` — **the full 39,942-row SACAA file, byte-identical to source** (per user's "Full 39,942-row SACAA file" choice). Compressed to ~3 MB by Android's default asset compression. Matches Step 9's `ZA-airspaces.txt` byte-identical convention.
- **Loading:** `Engine::openObstaclesDatabaseFromText(text)` calls `ObstacleStore::loadFromText(text)` which reuses the existing `parser::ObstacleParser::parseString(text)` API. Same data model as the existing `nativeLoadObstacles` (path-based) surface.
- **YAGNI note:** the bundled CSV is for runtime use. Tests do NOT load the full file (39K rows is too slow for a host test). Tests use small synthetic CSVs (5-10 rows) per the existing `airspace_overlap_test` precedent.

## Layer draw order (per frame)

```
1. tileRenderer_.drawFrame(snap)        ← bottom (Step 8)
2. airspaceRenderer_.drawFrame(snap)    ← fills + outlines (Step 9)
3. obstacleRenderer_.drawFrame(snap)    ← dots + labels (Step 10) — top
```

Obstacles on top so they're not occluded by translucent airspace fills.

## Per-frame allocation budget

- `ids_` — `std::vector<std::uint32_t>`, reserved to `kMaxVisibleObstacles = 512` at construction
- `atlas_` — single `ObstacleLabelAtlas` member, texture uploaded once in `attach()`
- Quad vertex buffers — drawn via client-side `glVertexAttribPointer` into stack arrays (Step 9 pattern)
- **Net per-frame allocations: zero**

## Status overlay (4-line layout)

```
cam:   lat=-26.1392 lon=28.2460 z=11.0
air:   airspaces: 12 visible / 316 total
obst:  obstacles: 47 visible / 39942 total
fs:    frames=N totalMs=T lastMs=L lastDtMs=D
```

`obst:` line is hidden (line removed entirely, not just zeroed) when `obstaclesState().total == 0`.

## Host tests (3 new, total 16 → 19)

1. **`obstacle_bbox_test`** — Parse a 5-row CSV via `loadFromText()`, verify `size() == 5`, query tight bbox around each point returns exactly 1 id, query non-overlapping bbox returns empty, `empty()` flips true after `close()`.
2. **`obstacle_color_test`** — Verify the substring type→color mapping for all 9 priority classes (tower, monopole, wind, antenna, mast, pole, chimney, building, power/pylon) including substring precedence (`"Wind Mast"` → wind color because `wind` is checked before `mast`); verify a clean unknown string and empty string both return white.
3. **`obstacle_label_atlas_test`** — Verify `kNumGlyphs == 40`, `kGlyphSizePx == 16`, `kAtlasSizePx == 256`; verify `glyphIndex()` returns correct offsets for digits, uppercase letters, separators; verify the empty/unknown glyph indices fall back to glyph 0.

## Verification (mirrors Steps 7/8/9)

After Task 6 (final):
- `cmake --build build && ctest --test-dir build --output-on-failure` → expect `100% tests passed, 0 tests failed out of 19`
- `.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks` → expect `BUILD SUCCESSFUL`
- `llvm-nm -D libaviation_engine.so | grep Java_com_openflightp | wc -l` → expect `33` per ABI (was `30` after Step 9)
- Both `.so` files > 3.2 MB
- `unzip -l app-debug.apk | grep ZA-obstacles` → expect one ~3 MB (compressed) entry

## Risks + mitigations

1. **Glyph atlas size vs. text variety** — CAA IDs use `[A-Z0-9_\-.]` only. 40-glyph atlas covers all observed cases. Per-label buffer sized to 24 chars; longest observed in source is 18.
2. **Bundled CSV reproducibility** — Slicing rule is fully deterministic (filter + sort by CAA_ID + take first N). The implementer must NOT use random sampling.
3. **Host-build parity** — `ObstacleStore::loadFromText` and `obstacleColor` are host-buildable without GL. `ObstacleLabelAtlas::init` is NDK-only (returns false on host); the host test exercises only `glyphIndex` and the constants.
4. **Atlas texture VRAM cost** — 256×256 RGBA = 256 KB. Negligible.
5. **Draw order bug** — Obstacles drawn AFTER airspaces ensures they're not occluded by translucent airspace fills. This is the reverse of the Step 8 / Step 9 ordering fix (the Step 9 fix was to draw airspaces after tiles; Step 10 adds a third layer on top).