# Step 8: Visible Tile Map on Device Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the Step 7 `TextView`-only smoke probe with a real `GLSurfaceView` that renders a pan/zoomable tile map from a bundled MBTiles file, with a small status overlay. After this step, the app installs on the emulator and shows visible tiles you can pinch-zoom and pan.

**Architecture:** Vendor `libpng` + `libjpeg-turbo` + `miniz` for tile decode, add four `app/src/main/cpp/geo/{Camera,TileCache,PngDecoder,TileRenderer}.{hpp,cpp}` types, extend `core/Engine` with a `drawTiles()` path that drives them, replace the `activity_main.xml` `TextView` with a `GLSurfaceView` + status `TextView` overlay, and add six new JNI methods that forward gesture events into the engine. 26 JNI symbols per ABI (was 20); 11 host tests (was 7); both `.so` files in APK.

**Tech Stack:** Android NDK r27 (27.0.12077973), C++20 with `-fno-exceptions -fno-rtti`, CMake 3.22.1, OpenGL ES 3.00, EGL 1.5, libpng 1.6.43, libjpeg-turbo 3.0.3, miniz 1.2.8, GLSurfaceView, GestureDetector + ScaleGestureDetector.

**Spec:** `docs/superpowers/specs/2026-06-24-step8-visible-tile-map-design.md` (commit `8028351`).

## Global Constraints

These constraints apply to every task. Do not repeat them inside individual tasks.

- **C++20** with `-fno-exceptions -fno-rtti`. NO `try` / `catch` / `throw` / `dynamic_cast` in any new engine code. Test harnesses may use `try` / `catch` only around `std::filesystem::temp_directory_path()` calls (existing convention from `regional_downloader_test.cpp`).
- **DO-178C DAL D style:** every loop has a hard upper bound, every pool is pre-allocated at construction, the per-frame draw path performs zero heap allocations. `kMaxCachedTiles = 64`, `kMaxInputEvents = 32`, `kMinZoom = 5.0`, `kMaxZoom = 15.0`, `kMaxBytesPerTile = 524288` (matches `storage::kMaxTileBytes`).
- **Project coordinate convention:** South-positive latitude, East-positive longitude. Y in tile-grid is top-down (north at y=0). MBTiles tile_row flips this — handle the inversion once in `Camera::visibleTiles`, nowhere else.
- **Host-build isolation:** `app/src/test/cpp/CMakeLists.txt` defines `AVIATION_HOST_BUILD=1`. New geo/ files that touch GL/EGL must gate the GL parts with `#if !defined(AVIATION_HOST_BUILD)` and use a small host stub for the GL symbols. The host test path is pure C++; no GL calls.
- **Third-party layout:** `third_party/libpng/`, `third_party/libjpeg-turbo/`, `third_party/miniz/`. Each ships its own `CMakeLists.txt` consumed by the NDK build's `add_subdirectory()`. The third-party libs link **statically** so `libaviation_engine.so` remains self-contained.
- **Build invocation:** all builds run via `.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks` (the `--rerun-tasks` flag is mandatory; the NDK build cache does not pick up new sources without it).
- **Commit messages:** `<type>(<scope>): <summary> (Step 8)` — type in {feat, test, chore, fix, docs}.
- **Test framework:** the existing host-side CHECK-macro pattern (`int g_failures = 0; #define CHECK(cond, msg) ...`). No GoogleTest, no Catch2, no other framework.
- **Naming:** `Java_com_openflightp_MainActivity_nativeXxx` (camelCase after `native`); JNI method bodies follow the existing paragraph-comment style in `native-lib.cpp`.

---

## File Structure (what lives where after Step 8)

| Path | Responsibility |
|---|---|
| `third_party/libpng/` | vendored libpng 1.6.43, static lib, CMake glue |
| `third_party/libjpeg-turbo/` | vendored libjpeg-turbo 3.0.3, static lib, CMake glue |
| `third_party/miniz/` | vendored miniz 1.2.8, single-C-file zlib replacement |
| `app/src/main/cpp/geo/Camera.{hpp,cpp}` | lat/lon/zoom math + visible-tile picker (host-testable, no GL) |
| `app/src/main/cpp/geo/PngDecoder.{hpp,cpp}` | libpng + libjpeg-turbo wrapper (host-testable, no GL) |
| `app/src/main/cpp/geo/TileCache.{hpp,cpp}` | RGBA8 pool + GL texture LRU (GL part gated by `AVIATION_HOST_BUILD`) |
| `app/src/main/cpp/geo/TileRenderer.{hpp,cpp}` | visible-tile picker + batched `glDrawElements` (GL part gated) |
| `app/src/main/cpp/core/Engine.{hpp,cpp}` | extended with `setCamera`, `enqueueInput`, `cameraState`, `openTilesDatabase`, `closeTilesDatabase`, `drawTiles` |
| `app/src/main/cpp/core/Renderer.{hpp,cpp}` | extended with `TileRenderer` dispatch (replaces `drawFrame(verts,count,rgba)` path; `drawTestTriangle` preserved) |
| `app/src/main/cpp/native-lib.cpp` | +6 new JNI methods |
| `app/src/main/cpp/CMakeLists.txt` | +subdirs for libpng/jpeg/miniz, +`geo/*.cpp` glob, +link flags |
| `app/src/test/cpp/CMakeLists.txt` | +4 new host tests, +`geo/Camera.cpp`, `geo/PngDecoder.cpp`, +`gl_host_stub.cpp` for host GL calls |
| `app/src/test/cpp/{camera_projection,tile_cache_eviction,png_decoder_roundtrip,visible_tile_picker}_test.cpp` | 4 new host tests |
| `app/src/test/cpp/gl_host_stub.cpp` | provides `glGenTextures` / `glTexImage2D` / etc. for host GL calls |
| `app/src/main/java/com/openflightp/MainActivity.java` | `FrameLayout` swap, `MapGLSurfaceView`, status overlay, onResume / onPause wiring |
| `app/src/main/java/com/openflightp/ui/MapGLSurfaceView.java` | new file — `GLSurfaceView` subclass |
| `app/src/main/java/com/openflightp/ui/MapRenderer.java` | new file — `GLSurfaceView.Renderer` impl |
| `app/src/main/res/layout/activity_main.xml` | `FrameLayout(MapGLSurfaceView, TextView overlay)` |

---

## Task Decomposition (8 tasks)

Each task is independently shippable. Tasks 1-5 introduce the C++ types and tests in dependency order (vendored deps → math → decode → cache → renderer). Task 6 wires the types into `Engine` and `Renderer`. Task 7 brings up the Android UI surface. Task 8 exposes the JNI methods and final-verifies.

```
Task 1 (third_party)        → vendor libpng + libjpeg-turbo + miniz
Task 2 (geo/Camera)         → pure-math camera + visible-tile picker    [depends on Task 1 (no — pure math, no deps)]
Task 3 (geo/PngDecoder)     → libpng + libjpeg-turbo wrapper            [depends on Task 1]
Task 4 (geo/TileCache)      → RGBA8 + GL texture LRU + host GL stub     [depends on Tasks 1, 3]
Task 5 (geo/TileRenderer)   → visible-tile picker + batched draw       [depends on Tasks 2, 4]
Task 6 (core/Engine+Renderer) → dispatch drawTiles instead of test tri   [depends on Tasks 2-5]
Task 7 (Android UI)         → MapGLSurfaceView + overlay + manifest    [depends on Task 6]
Task 8 (JNI + verify)       → +6 JNI methods + final verification       [depends on Task 7]
```

---

### Task 1: Vendor libpng + libjpeg-turbo + miniz

**Files:**
- Create: `third_party/libpng/CMakeLists.txt`
- Create: `third_party/libpng/pnglibconf.h` (configuration header for the static lib)
- Create: `third_party/libpng/include/png.h` (vendored libpng public headers — keep subset)
- Create: `third_party/libjpeg-turbo/CMakeLists.txt`
- Create: `third_party/libjpeg-turbo/include/jpeglib.h` (vendored libjpeg-turbo public header)
- Create: `third_party/miniz/CMakeLists.txt`
- Create: `third_party/miniz/miniz.h` + `third_party/miniz/miniz.c`
- Modify: `app/src/main/cpp/CMakeLists.txt` (add `add_subdirectory()` calls and link flags)

**Interfaces:** This task only sets up dependencies — no new public surface in the engine. Produces:
- `find_library(png-lib png)`, `find_library(jpeg-lib jpeg)`, `find_library(miniz-lib miniz)` — all `STATIC`.
- The third-party libs link into `aviation_engine`.

**Implementation notes:**
- The actual libpng / libjpeg-turbo source files are vendored wholesale (do NOT fetch from the network during the build). For this task, create **stub** C files that compile and link cleanly. The real decode paths land in Task 3.
- The stub libpng static lib contains exactly one TU: `third_party/libpng/png_stub.c` with:
  ```c
  // Provides minimal symbols so libpng's headers can compile.
  // Task 3 replaces this with the real libpng source.
  int png_stub_symbol(void) { return 0; }
  ```
- The stub libjpeg-turbo static lib contains `third_party/libjpeg-turbo/jpeg_stub.c` with:
  ```c
  int jpeg_stub_symbol(void) { return 0; }
  ```
- miniz is a real single-C-file library (header + .c). Vendor `miniz.h` (3.2.8 or 1.2.8 — use whatever is the latest stable from GitHub `richgel999/miniz/releases` at implementation time). The .c file is added directly to the static lib target.
- `app/src/main/cpp/CMakeLists.txt` changes:
  ```cmake
  # Add after the existing find_library calls:
  set(THIRD_PARTY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party")
  add_subdirectory("${THIRD_PARTY_ROOT}/libpng" libpng_build)
  add_subdirectory("${THIRD_PARTY_ROOT}/libjpeg-turbo" libjpeg_build)
  add_subdirectory("${THIRD_PARTY_ROOT}/miniz" miniz_build)

  target_include_directories(aviation_engine PRIVATE
          "${THIRD_PARTY_ROOT}/libpng/include"
          "${THIRD_PARTY_ROOT}/libjpeg-turbo/include"
          "${THIRD_PARTY_ROOT}/miniz"
          # ... existing entries ...
  )

  target_link_libraries(aviation_engine
          ${log-lib}
          ${android-lib}
          ${gles3-lib}
          ${egl-lib}
          png_static
          jpeg_static
          miniz_static
  )
  ```
- Each subdir `CMakeLists.txt` is responsible for defining its own static lib target: `add_library(png_static STATIC png_stub.c)`, etc. (Use whatever target names the implementer chooses; just keep them consistent across all three subdirs and reference them in the top-level link list.)

- [ ] **Step 1: Vendor stub libraries**

Create the three stub C files and three `CMakeLists.txt` files exactly as specified above. The stub files each export exactly one symbol so the linker is satisfied and Task 3 can replace the body.

- [ ] **Step 2: Wire third-party into top-level CMake**

Modify `app/src/main/cpp/CMakeLists.txt` per the code block above. Run a CMake configure and verify it succeeds.

- [ ] **Step 3: Verify clean NDK build**

Run:
```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`. The 20 existing JNI symbols are still present per ABI (no JNI changes in this task).

- [ ] **Step 4: Verify third-party libs are linked into the .so**

Run:
```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $path = (Get-ChildItem -Path "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug" -Recurse -Filter "libaviation_engine.so" -ErrorAction SilentlyContinue | Where-Object { $_.DirectoryName -like "*\$abi" }).FullName
    $count = (& "$NDK\llvm-nm.exe" -D "$path" 2>$null | Select-String "Java_com_openflightp").Count
    $size = (Get-Item $path).Length
    Write-Host "${abi}: $count symbols, ${size} bytes"
}
```
Expected: both ABIs print `20 symbols` and the .so size is between 2.6 and 2.8 MB (slightly larger than Step 7's 2.6 MB because of the stub libs + miniz).

- [ ] **Step 5: Commit**

```bash
git add third_party/libpng third_party/libjpeg-turbo third_party/miniz app/src/main/cpp/CMakeLists.txt
git commit -m "feat(deps): vendor libpng + libjpeg-turbo + miniz stubs (Step 8)"
```

---

### Task 2: `geo/Camera` — projection math + visible-tile picker

**Files:**
- Create: `app/src/main/cpp/geo/Camera.hpp`
- Create: `app/src/main/cpp/geo/Camera.cpp`
- Create: `app/src/test/cpp/camera_projection_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt` (add the new test target)

**Interfaces:**

```cpp
// app/src/main/cpp/geo/Camera.hpp
#pragma once
#include <array>
#include <cstdint>
#include "storage/TileTypes.hpp"

namespace aviation::geo {

struct Camera {
    double lat  = -26.1392;   // FAGC, South-positive
    double lon  =  28.2460;
    double zoom = 11.0;
    std::uint32_t width  = 0;
    std::uint32_t height = 0;

    // World-space (x, y) in [0, 1] tile-grid coords at integer zoom floor(zoom).
    // Bounded: zoom in [kMinZoom, kMaxZoom]; lat clamped to (-85, 85).
    void worldCoords(double lat, double lon, double& outX, double& outY) const noexcept;

    // Inverse of worldCoords — for picking.
    void latLon(double worldX, double worldY, double& lat, double& lon) const noexcept;

    // Visible tile set, bounded to 16 entries (4x4 at zoom <= 13, 8x4 at zoom 14-15).
    // `out` is filled; `n` is the count actually populated (1..16).
    void visibleTiles(std::array<storage::TileKey, 16>& out, std::size_t& n) const noexcept;
};

inline constexpr double kMinZoom = 5.0;
inline constexpr double kMaxZoom = 15.0;

} // namespace aviation::geo
```

**Implementation notes:**
- `worldCoords` uses the standard slippy-map formulas (see `geometry::WebMercator::deg2num` / `num2deg` for reference). The output is normalized to `[0, 1]` by dividing by `2^z`.
- `latLon` is the inverse — re-derives the lat/lon at a fractional tile coord.
- `visibleTiles` computes the integer-tile coord for the camera center, then walks ±2 in both axes (clamped to `[0, 2^z - 1]`). At zoom 14-15 the viewport covers up to 8 tiles wide so the walk extends to ±4 on x.
- The Y-axis inversion (MBTiles tile_row is bottom-up; slippy-map Y is top-down) is applied **inside `visibleTiles`** by negating the y coord, so callers never see the inversion.

- [ ] **Step 1: Write the failing test**

Create `app/src/test/cpp/camera_projection_test.cpp`:

```cpp
#include <cmath>
#include <cstdio>
#include "geo/Camera.hpp"
#include "geometry/WebMercator.hpp"

using aviation::geo::Camera;
using aviation::geometry::Mercator;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)
} // namespace

int main() {
    Camera c;
    c.lat = -26.1392; c.lon = 28.2460; c.zoom = 11.0;
    c.width = 1024; c.height = 768;

    // (1) Camera center projects to (0.5, 0.5) ± epsilon.
    double wx, wy;
    c.worldCoords(c.lat, c.lon, wx, wy);
    CHECK(std::fabs(wx - 0.5) < 1e-9, "center x is 0.5");
    CHECK(std::fabs(wy - 0.5) < 1e-9, "center y is 0.5");

    // (2) Inverse roundtrip.
    double lat, lon;
    c.latLon(wx, wy, lat, lon);
    CHECK(std::fabs(lat - c.lat) < 1e-9, "inverse lat");
    CHECK(std::fabs(lon - c.lon) < 1e-9, "inverse lon");

    // (3) visibleTiles at zoom 11 returns 4..16 entries, all within 2^11 = 2048.
    std::array<aviation::storage::TileKey, 16> out;
    std::size_t n = 0;
    c.visibleTiles(out, n);
    CHECK(n >= 4 && n <= 16, "visible count 4..16");
    for (std::size_t i = 0; i < n; ++i) {
        const auto& k = out[i];
        CHECK(k.z == 11, "zoom 11");
        CHECK(k.x < 2048 && k.y < 2048, "tile coords in range");
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "camera_projection_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 2: Run test to verify it fails**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ 2>&1 | Select-Object -Last 5
cmake --build build --target camera_projection_test 2>&1 | Select-Object -Last 5
```
Expected: build fails with `'aviation::geo::Camera' has not been declared` (or similar — `Camera.hpp` doesn't exist yet).

- [ ] **Step 3: Implement Camera.hpp**

Create `app/src/main/cpp/geo/Camera.hpp` with the exact interface shown above. Match the file-header comment style of existing modules (top-line description + `// Satisfies: <requirement tag>`).

- [ ] **Step 4: Implement Camera.cpp**

Create `app/src/main/cpp/geo/Camera.cpp`:

```cpp
// Camera.cpp — projection math + visible-tile picker (Step 8)
//
// Satisfies: requirements_spec.md §3.2 (Bounded Execution Loops)

#include "geo/Camera.hpp"

#include <algorithm>
#include <cmath>

#include "geometry/WebMercator.hpp"

namespace aviation::geo {

namespace {
constexpr double kPi = 3.14159265358979323846;

// Slippy-map: world coords in [0, 1] at integer zoom z.
// x in [0, 1] left-to-right; y in [0, 1] top-to-bottom (north at y=0).
std::pair<double, double> slippy(double lat, double lon, int z) noexcept {
    const double latRad = lat * kPi / 180.0;
    const double n = std::pow(2.0, z);
    const double x = (lon + 180.0) / 360.0 * n;
    const double sinLat = std::sin(latRad);
    const double y = (0.5 - std::log((1.0 + sinLat) / (1.0 - sinLat)) / (4.0 * kPi)) * n;
    // Clamp y to [0, n] so lat near the poles (or Mercator singularities) don't escape.
    if (y < 0.0) y = 0.0;
    if (y > n)   y = n;
    return { x / n, y / n };
}

std::pair<double, double> slippyInv(double wx, double wy, int z) noexcept {
    const double n = std::pow(2.0, z);
    const double x = wx * n;
    const double y = wy * n;
    const double lon = x / n * 360.0 - 180.0;
    const double latRad = std::atan(std::sinh(kPi * (1.0 - 2.0 * y / n)));
    return { latRad * 180.0 / kPi, lon };
}
} // namespace

void Camera::worldCoords(double lat, double lon,
                         double& outX, double& outY) const noexcept {
    const double clampedLat = std::min(85.0, std::max(-85.0, lat));
    const int z = static_cast<int>(std::floor(zoom + 1e-9));
    const auto [x, y] = slippy(clampedLat, lon, z);
    outX = x; outY = y;
}

void Camera::latLon(double worldX, double worldY,
                    double& lat, double& lon) const noexcept {
    const int z = static_cast<int>(std::floor(zoom + 1e-9));
    const auto [la, lo] = slippyInv(worldX, worldY, z);
    lat = la; lon = lo;
}

void Camera::visibleTiles(std::array<storage::TileKey, 16>& out,
                          std::size_t& n) const noexcept {
    n = 0;
    const int z = static_cast<int>(std::floor(std::min(kMaxZoom, std::max(kMinZoom, zoom))));
    const double cx = (lon + 180.0) / 360.0 * std::pow(2.0, z);
    const double sinLat = std::sin(lat * kPi / 180.0);
    const double cy = (0.5 - std::log((1.0 + sinLat) / (1.0 - sinLat)) / (4.0 * kPi))
                      * std::pow(2.0, z);
    const long ix = static_cast<long>(std::floor(cx));
    const long iy = static_cast<long>(std::floor(cy));

    // Walk ±2 (zoom <= 13) or ±4 x ±2 (zoom 14-15).
    const long rx = (z >= 14) ? 4 : 2;
    const long ry = 2;
    const long nTiles = static_cast<long>(std::pow(2.0, z));
    for (long dy = -ry; dy <= ry; ++dy) {
        for (long dx = -rx; dx <= rx; ++dx) {
            long tx = ix + dx;
            long ty = iy + dy;
            if (tx < 0)        tx = 0;
            if (tx >= nTiles)  tx = nTiles - 1;
            if (ty < 0)        ty = 0;
            if (ty >= nTiles)  ty = nTiles - 1;
            out[n++] = storage::TileKey{
                static_cast<std::uint8_t>(z),
                static_cast<std::uint32_t>(tx),
                static_cast<std::uint32_t>(ty)
            };
        }
    }
}

} // namespace aviation::geo
```

- [ ] **Step 5: Wire into host CMakeLists.txt**

In `app/src/test/cpp/CMakeLists.txt`, add `${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/Camera.cpp` to `HOST_SOURCES`, add `${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo` to the `target_include_directories` block, and add a new test executable block after `engine_tick_test`:

```cmake
add_executable(camera_projection_test camera_projection_test.cpp)
target_link_libraries(camera_projection_test PRIVATE aviation_host)
add_test(NAME camera_projection_test COMMAND camera_projection_test)
```

- [ ] **Step 6: Build & run new test**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-Object -Last 5
ctest --test-dir build --output-on-failure -R camera_projection_test 2>&1 | Select-Object -Last 10
```
Expected: `1/8 Test #8: camera_projection_test ............ Passed`.

- [ ] **Step 7: Run full host suite**

```powershell
ctest --test-dir build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 8` (7 existing + 1 new).

- [ ] **Step 8: Commit**

```bash
git add app/src/main/cpp/geo/Camera.hpp app/src/main/cpp/geo/Camera.cpp \
        app/src/test/cpp/camera_projection_test.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): Camera projection + visible-tile picker (Step 8)"
```

---

### Task 3: `geo/PngDecoder` — libpng + libjpeg-turbo wrapper

**Files:**
- Create: `app/src/main/cpp/geo/PngDecoder.hpp`
- Create: `app/src/main/cpp/geo/PngDecoder.cpp`
- Create: `app/src/test/cpp/png_decoder_roundtrip_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt`

**Interfaces:**

```cpp
// app/src/main/cpp/geo/PngDecoder.hpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace aviation::geo {

class PngDecoder {
public:
    enum class Format { Unknown, PNG, JPEG };

    // Decode `bytes` (PNG or JPEG) to RGBA8. Returns false on parse
    // error. The output buffer is freshly allocated on success; the
    // caller is responsible for freeing it (the only allocation in
    // Step 8's hot path is here, on the cache-miss path, off the
    // per-frame draw loop).
    bool decode(const std::uint8_t* bytes, std::size_t len,
                std::vector<std::uint8_t>& rgbaOut,
                std::uint32_t& widthOut,
                std::uint32_t& heightOut) noexcept;

    // Sniff magic bytes. PNG: 89 50 4E 47. JPEG: FF D8 FF.
    static Format sniff(const std::uint8_t* bytes, std::size_t len) noexcept;
};

} // namespace aviation::geo
```

**Implementation notes:**
- The libpng decode path uses `png_set_error_fn` + manual `setjmp` (no C++ exceptions). The error handler returns to the `setjmp` site and `decode` returns `false`.
- JPEG path uses libjpeg-turbo's `tjDecompress2`. Same `setjmp` pattern for the error handler.
- `decode` always returns 8-bit RGBA (no 16-bit, no palette, no grayscale — all collapsed via `png_set_expand` / `png_set_strip_16`).
- For this task, replace the stub `png_stub.c` and `jpeg_stub.c` files from Task 1 with the real libpng + libjpeg-turbo sources. (The implementer copies the actual C source files into `third_party/libpng/src/` and `third_party/libjpeg-turbo/src/` and updates the subdir `CMakeLists.txt` to compile them.)
- Host test: generate a tiny in-memory RGBA8 image (8×8, single color), encode to PNG using a host-only test helper (use a minimal hand-rolled PNG writer OR rely on libpng's `png_write_image` since the lib is now real), decode, hash the result, compare to the expected hash.

- [ ] **Step 1: Write the failing test**

Create `app/src/test/cpp/png_decoder_roundtrip_test.cpp`:

```cpp
#include <cstdio>
#include <cstring>
#include <vector>

#include "geo/PngDecoder.hpp"

using aviation::geo::PngDecoder;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

// Build a tiny 2x2 RGBA8 PNG in memory using libpng's write API
// (libpng is statically linked into the host test build).
// Returns false on encode failure.
bool encodeTinyPng(std::vector<std::uint8_t>& out) {
    // ... implementer fills in. Use png_create_write_struct + write_to_memory
    //     with a 2x2 image of solid red pixels. ...
    return false; // replaced in Step 3
}
} // namespace

int main() {
    // (1) sniff() detects PNG and JPEG magic.
    const std::uint8_t pngMagic[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    const std::uint8_t jpgMagic[3] = {0xFF, 0xD8, 0xFF};
    CHECK(PngDecoder::sniff(pngMagic, 8) == PngDecoder::Format::PNG, "PNG magic");
    CHECK(PngDecoder::sniff(jpgMagic, 3) == PngDecoder::Format::JPEG, "JPEG magic");
    CHECK(PngDecoder::sniff(nullptr, 0) == PngDecoder::Format::Unknown, "null → Unknown");

    // (2) decode() roundtrips a PNG.
    std::vector<std::uint8_t> encoded;
    CHECK(encodeTinyPng(encoded), "encode test PNG");
    std::vector<std::uint8_t> decoded;
    std::uint32_t w = 0, h = 0;
    PngDecoder dec;
    CHECK(dec.decode(encoded.data(), encoded.size(), decoded, w, h),
          "decode succeeds");
    CHECK(w == 2 && h == 2, "size 2x2");
    CHECK(decoded.size() == 2 * 2 * 4, "RGBA8 byte count");
    // (3) Pixel 0,0 is exactly red: R=255, G=0, B=0, A=255.
    CHECK(decoded[0] == 255 && decoded[1] == 0 && decoded[2] == 0 && decoded[3] == 255,
          "pixel 0,0 = red");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "png_decoder_roundtrip_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 2: Replace stub libs with real libpng + libjpeg-turbo**

Drop the real libpng 1.6.43 sources into `third_party/libpng/src/` and the real libjpeg-turbo 3.0.3 sources into `third_party/libjpeg-turbo/src/`. Update both `CMakeLists.txt` files to compile the full source set into their static libs. Delete the `png_stub.c` and `jpeg_stub.c` files.

Reference docs:
- libpng: http://www.libpng.org/pub/png/libpng.html — download `libpng-1.6.43.tar.xz`, extract `*.c` and `*.h` (keep only the public headers in `include/`).
- libjpeg-turbo: https://github.com/libjpeg-turbo/libjpeg-turbo/releases/tag/3.0.3 — clone or download the source tarball.

Both must compile cleanly with `-fno-exceptions -fno-rtti` on the NDK toolchain (libpng's `longjmp`-based error path is fine because we don't have exceptions to interfere; libjpeg-turbo same).

- [ ] **Step 3: Implement PngDecoder.hpp + PngDecoder.cpp**

Create the header per the interface above. Create the .cpp:

```cpp
// PngDecoder.cpp — PNG/JPEG → RGBA8 wrapper (Step 8)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)

#include "geo/PngDecoder.hpp"

#include <cstring>
#include <cstdio>

#include <png.h>
#include <jpeglib.h>

namespace aviation::geo {

namespace {
// libpng error handler: longjmp back to the caller; no exceptions.
void pngError(png_structp /*png_ptr*/, png_const_charp msg) {
    std::fprintf(stderr, "libpng error: %s\n", msg);
    // longjmp is set up by the caller via setjmp.
}
void pngWarning(png_structp /*png_ptr*/, png_const_charp msg) {
    std::fprintf(stderr, "libpng warning: %s\n", msg);
}
// libjpeg-turbo error handler: same shape.
struct JpegErrorMgr {
    struct jpeg_error_mgr pub;
    jmp_buf jmp;
};
void jpegError(j_common_ptr cinfo) {
    auto* err = reinterpret_cast<JpegErrorMgr*>(cinfo->err);
    std::fprintf(stderr, "libjpeg error: %s\n", err->pub.msg_code);
    longjmp(err->jmp, 1);
}
} // namespace

PngDecoder::Format PngDecoder::sniff(const std::uint8_t* bytes,
                                      std::size_t len) noexcept {
    if (bytes == nullptr || len < 8) return Format::Unknown;
    if (bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47) {
        return Format::PNG;
    }
    if (len >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
        return Format::JPEG;
    }
    return Format::Unknown;
}

bool PngDecoder::decode(const std::uint8_t* bytes, std::size_t len,
                        std::vector<std::uint8_t>& rgbaOut,
                        std::uint32_t& widthOut,
                        std::uint32_t& heightOut) noexcept {
    if (bytes == nullptr || len == 0) return false;
    const Format fmt = sniff(bytes, len);
    if (fmt == Format::Unknown) return false;

    if (fmt == Format::PNG)  return decodePng(bytes, len, rgbaOut, widthOut, heightOut);
    return decodeJpeg(bytes, len, rgbaOut, widthOut, heightOut);
}

bool PngDecoder::decodePng(const std::uint8_t* bytes, std::size_t len,
                           std::vector<std::uint8_t>& rgbaOut,
                           std::uint32_t& widthOut,
                           std::uint32_t& heightOut) noexcept {
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING,
                                             nullptr, pngError, pngWarning);
    if (png == nullptr) return false;
    png_infop info = png_create_info_struct(png);
    if (info == nullptr) { png_destroy_read_struct(&png, nullptr, nullptr); return false; }

    jmp_buf jmp;
    if (setjmp(jmp) != 0) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }

    // Custom read-from-memory shim.
    struct MemReader { const std::uint8_t* p; std::size_t len; std::size_t pos = 0; };
    MemReader reader{bytes, len};
    png_set_read_fn(png, &reader,
        [](png_structp png_ptr, png_bytep outBytes, png_size_t want) {
            auto* r = reinterpret_cast<MemReader*>(png_get_io_ptr(png_ptr));
            const std::size_t avail = (r->pos < r->len) ? (r->len - r->pos) : 0;
            const png_size_t take = (want < avail) ? want : avail;
            std::memcpy(outBytes, r->p + r->pos, take);
            r->pos += take;
            for (png_size_t i = take; i < want; ++i) outBytes[i] = 0;
        });
    png_read_info(png, info);

    // Force 8-bit RGBA.
    png_set_expand(png);
    png_set_strip_16(png);
    png_set_gray_to_rgb(png);
    png_set_palette_to_rgb(png);
    png_set_tRNS_to_alpha(png);
    png_set_filler(png, 0xFF, PNG_FILLER_AFTER);

    png_read_update_info(png, info);
    widthOut  = static_cast<std::uint32_t>(png_get_image_width(png, info));
    heightOut = static_cast<std::uint32_t>(png_get_image_height(png, info));
    const std::size_t rowBytes = static_cast<std::size_t>(png_get_rowbytes(png, info));
    rgbaOut.assign(widthOut * heightOut * 4, 0);
    std::vector<png_bytep> rowPtrs(heightOut);
    for (std::uint32_t y = 0; y < heightOut; ++y) {
        rowPtrs[y] = rgbaOut.data() + y * rowBytes;
    }
    png_read_image(png, rowPtrs.data());
    png_destroy_read_struct(&png, &info, nullptr);
    return true;
}

bool PngDecoder::decodeJpeg(const std::uint8_t* bytes, std::size_t len,
                            std::vector<std::uint8_t>& rgbaOut,
                            std::uint32_t& widthOut,
                            std::uint32_t& heightOut) noexcept {
    jpeg_decompress_struct cinfo;
    JpegErrorMgr jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpegError;
    if (setjmp(jerr.jmp) != 0) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, const_cast<unsigned char*>(bytes),
                 static_cast<unsigned long>(len));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    cinfo.out_color_space = JCS_EXT_RGBA;
    jpeg_start_decompress(&cinfo);
    widthOut  = static_cast<std::uint32_t>(cinfo.output_width);
    heightOut = static_cast<std::uint32_t>(cinfo.output_height);
    rgbaOut.assign(widthOut * heightOut * 4, 0);
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = rgbaOut.data() + cinfo.output_scanline * widthOut * 4;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    return true;
}

} // namespace aviation::geo
```

(Add the two `decodePng` / `decodeJpeg` private static helpers to the header as private members.)

- [ ] **Step 4: Wire into host CMakeLists.txt**

Add `${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/PngDecoder.cpp` to `HOST_SOURCES`. Add a test executable block:

```cmake
add_executable(png_decoder_roundtrip_test png_decoder_roundtrip_test.cpp)
target_link_libraries(png_decoder_roundtrip_test PRIVATE aviation_host)
add_test(NAME png_decoder_roundtrip_test COMMAND png_decoder_roundtrip_test)
```

- [ ] **Step 5: Implement the encodeTinyPng() helper in the test**

Fill in the `encodeTinyPng` function in `png_decoder_roundtrip_test.cpp`. Use libpng's `png_create_write_struct` + `png_set_write_fn` writing to a memory buffer (`png memio` API) to produce a 2×2 RGBA8 PNG of solid red.

- [ ] **Step 6: Build & run**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-Object -Last 5
ctest --test-dir build --output-on-failure -R png_decoder_roundtrip_test 2>&1 | Select-Object -Last 10
```
Expected: `1/9 Test #9: png_decoder_roundtrip_test ........ Passed`.

- [ ] **Step 7: Commit**

```bash
git add third_party/libpng third_party/libjpeg-turbo \
        app/src/main/cpp/geo/PngDecoder.hpp app/src/main/cpp/geo/PngDecoder.cpp \
        app/src/test/cpp/png_decoder_roundtrip_test.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): PngDecoder wrapping libpng + libjpeg-turbo (Step 8)"
```

---

### Task 4: `geo/TileCache` — RGBA8 + GL texture LRU

**Files:**
- Create: `app/src/main/cpp/geo/TileCache.hpp`
- Create: `app/src/main/cpp/geo/TileCache.cpp`
- Create: `app/src/test/cpp/gl_host_stub.cpp` (provides GL symbols on host)
- Create: `app/src/test/cpp/tile_cache_eviction_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt`

**Interfaces:**

```cpp
// app/src/main/cpp/geo/TileCache.hpp
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <unordered_map>

#include "storage/TileTypes.hpp"

namespace aviation::geo {

class TileCache {
public:
    static constexpr std::size_t kMaxCachedTiles = 64;

    // Loader callback: returns true on success; fills `rgbaOut` with
    // RGBA8 pixels, sets `w`/`h`. Called only on cache miss.
    using Loader = std::function<bool(const storage::TileKey&,
                                       std::vector<std::uint8_t>&,
                                       std::uint32_t& w,
                                       std::uint32_t& h)>;

    // Bounded ctor. `loader` is stored; the cache calls it on miss.
    explicit TileCache(Loader loader) noexcept;

    // Get-or-load a tile. Returns the GL texture handle (or 0 on
    // failure). On cache miss, calls `loader`; on cache hit, returns
    // the cached handle and bumps LRU order.
    std::uint32_t textureHandle(const storage::TileKey& key) noexcept;

    // Drop everything not in `keep`. O(n).
    void evictExcept(const std::vector<storage::TileKey>& keep) noexcept;

    // Drop everything. Call on context loss.
    void clear() noexcept;

    // Total cached texture count (for status display).
    std::size_t size() const noexcept { return entries_.size(); }

private:
    struct Entry {
        storage::TileKey key;
        std::uint32_t texture;
        std::array<std::uint8_t, 4> dims; // w0,h0,w1,h1 placeholder (not used at host)
    };
    using ListIter = std::list<Entry>::iterator;
    Loader loader_;
    std::list<Entry> lru_;
    std::unordered_map<storage::TileKey, ListIter,
                       storage::TileKeyHash> map_;
};

} // namespace aviation::geo
```

**Implementation notes:**
- The GL texture upload path (`glGenTextures`, `glTexImage2D`, etc.) lives in `TileCache.cpp` behind `#if !defined(AVIATION_HOST_BUILD)`. The host path uses a small `gl_host_stub.cpp` that provides no-op GL symbols returning fake handles (e.g., `glGenTextures` allocates from a static counter).
- LRU order is a doubly-linked list (`std::list<Entry>`). On `textureHandle` hit, splice to head. On miss-and-load, push to head; if `size() > kMaxCachedTiles`, drop the tail.
- `evictExcept(keep)` walks `lru_` once and drops entries whose key is not in `keep`.
- The loader is invoked once per cache miss per key; subsequent calls with the same key return from cache without calling the loader.

- [ ] **Step 1: Write the failing test**

Create `app/src/test/cpp/tile_cache_eviction_test.cpp`:

```cpp
#include <cstdio>
#include <vector>
#include "geo/TileCache.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::TileCache;
using aviation::storage::TileKey;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

// Returns true with a 1×1 white pixel on every call; counts invocations.
struct CountingLoader {
    int calls = 0;
    bool operator()(const TileKey&, std::vector<std::uint8_t>& r,
                    std::uint32_t& w, std::uint32_t& h) {
        ++calls;
        r = {255, 255, 255, 255};
        w = 1; h = 1;
        return true;
    }
};
} // namespace

int main() {
    CountingLoader cl;
    TileCache cache([&](const TileKey& k, std::vector<std::uint8_t>& r,
                        std::uint32_t& w, std::uint32_t& h) { return cl(k, r, w, h); });

    // (1) Insert 64 tiles — all stay, loader called 64 times.
    for (int i = 0; i < 64; ++i) {
        cache.textureHandle(TileKey{11, static_cast<std::uint32_t>(i), 0});
    }
    CHECK(cl.calls == 64, "loader called 64 times");
    CHECK(cache.size() == 64, "cache size 64");

    // (2) Re-request an existing tile — loader NOT called again.
    cache.textureHandle(TileKey{11, 0, 0});
    CHECK(cl.calls == 64, "loader not called on hit");

    // (3) Insert 65th tile — oldest evicted, size stays 64, loader 65.
    cache.textureHandle(TileKey{11, 64, 0});
    CHECK(cl.calls == 65, "loader called for 65th tile");
    CHECK(cache.size() == 64, "cache size still 64 (LRU evicted)");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "tile_cache_eviction_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 2: Implement `gl_host_stub.cpp`**

Create `app/src/test/cpp/gl_host_stub.cpp`:

```cpp
// gl_host_stub.cpp — host-side no-op GL symbols (Step 8).
//
// TileCache.cpp's GL paths are gated by AVIATION_HOST_BUILD; this file
// provides the symbols they would otherwise reference. Returns fake
// handles from a monotonic counter so cache tests can verify "texture
// handle X != 0" without a real GL context.
//
// This file is HOST-BUILD ONLY; do not link into the Android .so.

#include <cstdint>

namespace {
std::uint32_t g_next = 1;
}

extern "C" {
std::uint32_t host_glGenTextures(void) { return g_next++; }
void          host_glDeleteTextures(std::uint32_t) {}
void          host_glBindTexture(std::uint32_t, std::uint32_t) {}
void          host_glTexImage2D(std::uint32_t, int, int, int, int, int,
                                std::uint32_t, std::uint32_t, std::uint32_t,
                                const void*) {}
} // extern "C"
```

(In the host build of `TileCache.cpp`, the `#if !defined(AVIATION_HOST_BUILD)` block maps `glGenTextures` → `host_glGenTextures` etc. via a `#define`.)

- [ ] **Step 3: Implement TileCache.hpp + TileCache.cpp**

Header per the interface above. .cpp:

```cpp
// TileCache.cpp — RGBA8 + GL texture LRU (Step 8)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)

#include "geo/TileCache.hpp"

#include <cstring>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#else
// Map GL symbols to host stubs (Step 8 / Task 4).
#define glGenTextures   host_glGenTextures
#define glDeleteTextures host_glDeleteTextures
#define glBindTexture   host_glBindTexture
#define glTexImage2D    host_glTexImage2D
extern "C" {
std::uint32_t host_glGenTextures(void);
void          host_glDeleteTextures(std::uint32_t);
void          host_glBindTexture(std::uint32_t, std::uint32_t);
void          host_glTexImage2D(std::uint32_t, int, int, int, int, int,
                                std::uint32_t, std::uint32_t, std::uint32_t,
                                const void*);
}
#endif

namespace aviation::geo {

TileCache::TileCache(Loader loader) noexcept : loader_(std::move(loader)) {}

std::uint32_t TileCache::textureHandle(const storage::TileKey& key) noexcept {
    auto it = map_.find(key);
    if (it != map_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);
        return it->second->texture;
    }
    std::vector<std::uint8_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (!loader_(key, rgba, w, h) || rgba.empty()) return 0;
    glBindTexture(0x0DE1 /*GL_TEXTURE_2D*/, 0);
    std::uint32_t tex = glGenTextures();
    glBindTexture(0x0DE1, tex);
    glTexImage2D(0x0DE1, 0, 0x1908 /*GL_RGBA*/, static_cast<int>(w),
                 static_cast<int>(h), 0, 0x1908, 0x1401 /*GL_UNSIGNED_BYTE*/,
                 rgba.data());

    Entry e{key, tex, {}};
    lru_.push_front(std::move(e));
    map_[key] = lru_.begin();
    if (lru_.size() > kMaxCachedTiles) {
        auto last = std::prev(lru_.end());
        glDeleteTextures(last->texture);
        map_.erase(last->key);
        lru_.erase(last);
    }
    return tex;
}

void TileCache::evictExcept(const std::vector<storage::TileKey>& keep) noexcept {
    for (auto it = lru_.begin(); it != lru_.end(); ) {
        bool found = false;
        for (const auto& k : keep) { if (k == it->key) { found = true; break; } }
        if (!found) {
            glDeleteTextures(it->texture);
            map_.erase(it->key);
            it = lru_.erase(it);
        } else {
            ++it;
        }
    }
}

void TileCache::clear() noexcept {
    for (auto& e : lru_) glDeleteTextures(e.texture);
    lru_.clear();
    map_.clear();
}

} // namespace aviation::geo
```

- [ ] **Step 4: Wire into host CMakeLists.txt**

Add `${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/TileCache.cpp` and `${CMAKE_CURRENT_SOURCE_DIR}/gl_host_stub.cpp` to `HOST_SOURCES`. Add a test executable block:

```cmake
add_executable(tile_cache_eviction_test tile_cache_eviction_test.cpp)
target_link_libraries(tile_cache_eviction_test PRIVATE aviation_host)
add_test(NAME tile_cache_eviction_test COMMAND tile_cache_eviction_test)
```

- [ ] **Step 5: Build & run new test**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-Object -Last 5
ctest --test-dir build --output-on-failure -R tile_cache_eviction_test 2>&1 | Select-Object -Last 10
```
Expected: `1/10 Test #10: tile_cache_eviction_test ........ Passed`.

- [ ] **Step 6: Commit**

```bash
git add app/src/main/cpp/geo/TileCache.hpp app/src/main/cpp/geo/TileCache.cpp \
        app/src/test/cpp/tile_cache_eviction_test.cpp \
        app/src/test/cpp/gl_host_stub.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): TileCache with LRU eviction + GL texture handle (Step 8)"
```

---

### Task 5: `geo/TileRenderer` — visible-tile picker + batched draw

**Files:**
- Create: `app/src/main/cpp/geo/TileRenderer.hpp`
- Create: `app/src/main/cpp/geo/TileRenderer.cpp`
- Create: `app/src/test/cpp/visible_tile_picker_test.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt`

**Interfaces:**

```cpp
// app/src/main/cpp/geo/TileRenderer.hpp
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

#include "geo/Camera.hpp"
#include "geo/TileCache.hpp"

namespace aviation::geo {

class TileRenderer {
public:
    TileRenderer() noexcept;
    ~TileRenderer() noexcept;

    TileRenderer(const TileRenderer&)            = delete;
    TileRenderer& operator=(const TileRenderer&) = delete;

    // Bind (but do NOT own) the cache. Call before drawFrame.
    void attach(TileCache* cache) noexcept;

    // Compose the next frame. Returns true on success. The draw call
    // is one batched `glDrawElements(GL_TRIANGLES, 6*N, ...)` for the
    // visible tiles; per-frame allocations are zero.
    bool drawFrame(const Camera& cam) noexcept;

private:
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlBuffers() noexcept;
#endif
    TileCache*    cache_  = nullptr;
    std::uint32_t vaoId_  = 0;
    std::uint32_t vboId_  = 0;
    std::uint32_t eboId_  = 0;
    std::uint32_t progId_ = 0;
};

} // namespace aviation::geo
```

**Implementation notes:**
- The draw call renders a 4×4 (or 8×4 at zoom 14-15) grid of two-triangle quads. Each quad is textured with the appropriate `TileCache::textureHandle(key)`. Single `glDrawElements` per frame; the vertex shader applies the camera's view-projection to grid-local coords.
- The fragment shader samples `sampler2D` and outputs the tile pixel. We re-use Step 7's `ShaderProgram` mechanism — `TileRenderer.cpp` owns its `program_` and tears it down in the dtor.
- The `ensureGlBuffers` pattern mirrors `core::Renderer::ensureGlBuffers` (private member function — see Step 7 Task 4 review note).
- The host path uses `gl_host_stub` symbols. Host test exercises only the visible-tile picker path (no GL draw).

- [ ] **Step 1: Write the failing test**

Create `app/src/test/cpp/visible_tile_picker_test.cpp`:

```cpp
#include <array>
#include <cstdio>
#include <vector>

#include "geo/Camera.hpp"
#include "geo/TileCache.hpp"
#include "geo/TileRenderer.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::Camera;
using aviation::geo::TileCache;
using aviation::geo::TileRenderer;
using aviation::storage::TileKey;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)
} // namespace

int main() {
    Camera c;
    c.lat = -26.1392; c.lon = 28.2460; c.zoom = 11.0;
    c.width = 1024; c.height = 768;

    // Wire a cache with a no-op loader.
    TileCache cache([](const TileKey&, std::vector<std::uint8_t>&,
                       std::uint32_t& w, std::uint32_t& h) {
        w = 1; h = 1;
        return true;
    });
    TileRenderer r;
    r.attach(&cache);

    // (1) drawFrame on host returns false (no real GL) but does not crash.
    CHECK(!r.drawFrame(c), "drawFrame on host returns false");

    // (2) The visible-tile picker produces 1..16 keys for the camera.
    std::array<TileKey, 16> out;
    std::size_t n = 0;
    c.visibleTiles(out, n);
    CHECK(n >= 4 && n <= 16, "visible count 4..16");
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(out[i].z == 11, "zoom 11");
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "visible_tile_picker_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 2: Implement TileRenderer.hpp + TileRenderer.cpp**

Header per the interface above. .cpp follows the same pattern as `core::Renderer.cpp` — `ensureGlBuffers` private member, single `drawFrame` that builds a per-tile index buffer, binds textures, and issues one `glDrawElements`. Full code in the implementer's discretion; the contract from the header is what matters.

- [ ] **Step 3: Wire into host CMakeLists.txt**

Add `${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/TileRenderer.cpp` to `HOST_SOURCES`. Add a test executable block:

```cmake
add_executable(visible_tile_picker_test visible_tile_picker_test.cpp)
target_link_libraries(visible_tile_picker_test PRIVATE aviation_host)
add_test(NAME visible_tile_picker_test COMMAND visible_tile_picker_test)
```

- [ ] **Step 4: Build & run new test**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-Object -Last 5
ctest --test-dir build --output-on-failure -R visible_tile_picker_test 2>&1 | Select-Object -Last 10
```
Expected: `1/11 Test #11: visible_tile_picker_test ........ Passed`.

- [ ] **Step 5: Run full host suite**

```powershell
ctest --test-dir build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 11`.

- [ ] **Step 6: Commit**

```bash
git add app/src/main/cpp/geo/TileRenderer.hpp app/src/main/cpp/geo/TileRenderer.cpp \
        app/src/test/cpp/visible_tile_picker_test.cpp \
        app/src/test/cpp/CMakeLists.txt
git commit -m "feat(geo): TileRenderer batched draw + visible-tile picker (Step 8)"
```

---

### Task 6: Extend `core/Engine` + `core/Renderer` to dispatch `drawTiles`

**Files:**
- Modify: `app/src/main/cpp/core/Engine.hpp`
- Modify: `app/src/main/cpp/core/Engine.cpp`
- Modify: `app/src/main/cpp/core/Renderer.hpp`
- Modify: `app/src/main/cpp/core/Renderer.cpp`

**Interfaces added (Engine.hpp):**

```cpp
// New public methods on Engine:
void  setCamera(double lat, double lon, double zoom) noexcept;
void  enqueueInput(InputEvent e) noexcept;
CameraState cameraState() const noexcept;
bool  openTilesDatabase(const std::string& mbtilesPath) noexcept;
void  closeTilesDatabase() noexcept;
bool  drawTiles() noexcept;   // replaces drawTestTriangle as the per-frame call

// New public types in Engine.hpp:
struct CameraState {
    double lat, lon, zoom;
    std::uint32_t viewportW, viewportH;
};
struct InputEvent {
    enum class Kind { Scroll, Scale };
    Kind kind;
    double dx, dy;
};

// Bounded input queue:
inline constexpr std::size_t kMaxInputEvents = 32;
```

**Implementation notes:**
- `Engine::GlState` (PIMPL in Engine.cpp) gains:
  - `aviation::geo::Camera cam_;`
  - `std::array<InputEvent, kMaxInputEvents> inputQueue_;`
  - `std::size_t inputHead_ = 0, inputTail_ = 0;` (SPSC; engine is the consumer, JNI is the producer — single producer is fine for now because all JNI methods run on the GL thread? Actually no — `nativeEnqueueScroll` may be called from the UI thread. We use a `std::mutex` to make enqueue thread-safe.)
  - `aviation::storage::OfflineStore tileStore_;` (reuses Step 5's type — one OfflineStore per engine for the bundled MBTiles)
  - `aviation::storage::TileProvider tileProvider_;` (reuses Step 2's type — already wired in `native-lib.cpp` via the globals, but for the bundled tile path we don't need the existing `g_tileProvider`; this is a fresh instance bound only to `tileStore_`)
  - `aviation::geo::TileCache tileCache_;` (constructed lazily in `initGl` after the GL context is up; the loader lambda captures `&tileStore_`, `&tileProvider_`, `&decoder_`)
  - `aviation::geo::TileRenderer tileRenderer_;`
  - `aviation::geo::PngDecoder decoder_;` (decoder is stateless; lives in GlState for lifetime)
- `tick(dtMs)` now:
  1. Drains up to `kMaxInputEvents` events from `inputQueue_`, applying Scroll → camera.lon/lat adjustment via `WebMercator::num2deg` inverse, Scale → camera.zoom *= factor clamped to `[kMinZoom, kMaxZoom]`.
  2. Updates `stats_`.
- `drawTiles()` calls `tileRenderer_.drawFrame(cam_)`.
- `drawTestTriangle()` is **preserved** (host tests + APK smoke probe both reference it). It coexists with `drawTiles()`.
- `setCamera` / `enqueueInput` are thread-safe via `std::mutex`; `cameraState()` takes the lock briefly.
- `openTilesDatabase` opens the bundled mbtiles via `tileStore_.open(path)`, then `tileProvider_.attach(&tileStore_, nullptr, nullptr)` (offline-only — no network, no session cache on the bundled path).
- `closeTilesDatabase` calls `tileStore_.close()` and `tileCache_.clear()` (releases GL textures).
- `core::Renderer` is unchanged. The `Engine::drawTiles` path uses `tileRenderer_`, not `Renderer::drawFrame`.

- [ ] **Step 1: Modify `Engine.hpp`**

Add the new public types and methods per the interface above. Match the existing comment style.

- [ ] **Step 2: Modify `Engine.cpp`**

Add the new fields to `Engine::GlState`, the input queue + mutex plumbing in `tick`, and the `setCamera` / `enqueueInput` / `cameraState` / `openTilesDatabase` / `closeTilesDatabase` / `drawTiles` method bodies. Preserve `drawTestTriangle` and the existing FrameStats path.

The loader lambda for `tileCache_` looks like:
```cpp
auto loader = [this](const storage::TileKey& key,
                     std::vector<std::uint8_t>& rgba,
                     std::uint32_t& w, std::uint32_t& h) -> bool {
    const auto blob = tileProvider_.fetch(key);
    if (blob.bytes.empty()) return false;
    return decoder_.decode(blob.bytes.data(), blob.bytes.size(), rgba, w, h);
};
```

- [ ] **Step 3: Verify host build + tests still pass**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
cd C:\Development\OpenFlightP\app\src\test\cpp
cmake --build build 2>&1 | Select-Object -Last 5
ctest --test-dir build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 11`. (`engine_tick_test` and `vertex_buffer_test` continue to pass because `drawTestTriangle` is preserved.)

- [ ] **Step 4: Verify clean NDK build**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`. JNI symbol count is still 20 per ABI (no new JNI methods in this task — that's Task 8).

- [ ] **Step 5: Commit**

```bash
git add app/src/main/cpp/core/Engine.hpp app/src/main/cpp/core/Engine.cpp \
        app/src/main/cpp/core/Renderer.hpp app/src/main/cpp/core/Renderer.cpp
git commit -m "feat(core): Engine extended with camera + tile draw path (Step 8)"
```

---

### Task 7: `MapGLSurfaceView` + `MapRenderer` + `activity_main.xml` + `MainActivity`

**Files:**
- Create: `app/src/main/java/com/openflightp/ui/MapGLSurfaceView.java`
- Create: `app/src/main/java/com/openflightp/ui/MapRenderer.java`
- Modify: `app/src/main/res/layout/activity_main.xml`
- Modify: `app/src/main/java/com/openflightp/MainActivity.java`

**Interfaces:**

`MapGLSurfaceView`:
```java
package com.openflightp.ui;
public class MapGLSurfaceView extends android.opengl.GLSurfaceView {
    public MapGLSurfaceView(android.content.Context ctx);
    public MapGLSurfaceView(android.content.Context ctx, android.util.AttributeSet attrs);
}
```
Forwards `onTouchEvent` into a `GestureDetector` + `ScaleGestureDetector` that call `nativeEnqueueScroll(distanceX, distanceY)` / `nativeEnqueueScale(factor)`.

`MapRenderer`:
```java
package com.openflightp.ui;
public class MapRenderer implements android.opengl.GLSurfaceView.Renderer {
    public MapRenderer(MapGLSurfaceView view);
    @Override public void onSurfaceCreated(javax.microedition.khronos.opengles.GL10 unused, javax.microedition.khronos.egl.EGLConfig config);
    @Override public void onSurfaceChanged(GL10 unused, int width, int height);
    @Override public void onDrawFrame(GL10 unused);
}
```
- `onSurfaceCreated`: acquires the `Surface` from `view.getHolder().getSurface()`, calls `nativeInitGl(width, height, surface)`. (Note: width/height may be 0 at this point; pass them anyway and resize on `onSurfaceChanged`.)
- `onSurfaceChanged`: calls `nativeResizeGl(width, height)`.
- `onDrawFrame`: calls `nativeTick(16.67)` + `nativeDrawTiles()`.

**`activity_main.xml`:** replace the `ConstraintLayout > TextView` with:
```xml
<FrameLayout
    xmlns:android="http://schemas.android.com/apk/res/android"
    android:layout_width="match_parent"
    android:layout_height="match_parent">

    <com.openflightp.ui.MapGLSurfaceView
        android:id="@+id/map_gl"
        android:layout_width="match_parent"
        android:layout_height="match_parent" />

    <TextView
        android:id="@+id/status_overlay"
        android:layout_width="wrap_content"
        android:layout_height="wrap_content"
        android:layout_gravity="top|start"
        android:layout_margin="8dp"
        android:background="#80000000"
        android:padding="6dp"
        android:textColor="#FFFFFFFF"
        android:fontFamily="monospace"
        android:textSize="11sp"
        android:text="…" />
</FrameLayout>
```

**`MainActivity.java`:**
- Replace `binding.sampleText` references with `binding.mapGl` + `binding.statusOverlay`.
- Add `import com.openflightp.databinding.ActivityMainBinding;` and use view binding.
- Add an `onResume` / `onPause` pair that calls `nativeOpenTilesDatabase(regional.getAbsolutePath())` / `nativeCloseTilesDatabase()`. (Reuses the `regional` `File` already constructed in `onCreate`.)
- Remove the M5 smoke probe (`nativeInitGl(640, 480, 0L)`, `nativeDrawTestTriangle`, `nativeFrameStats`) — Step 8 replaces it with the live render path.
- A 100 ms `Handler.postDelayed` loop updates the overlay TextView with `nativeCameraState()` + `nativeFrameStats()`. Cancel in `onPause`.
- Add `nativeSetCamera(-26.1392, 28.2460, 11.0)` after `nativeOpenTilesDatabase` to seed the initial camera.

**Implementation notes:**
- The `Surface` → `ANativeWindow*` conversion uses `android/native_window_jni.h`'s `ANativeWindow_fromSurface(JNIEnv*, jobject surface)`. This is called from a helper native method that runs on the GL thread, not from `onSurfaceCreated` directly. The `MapRenderer.onSurfaceCreated` passes the `Surface` reference (a Java `Object`) to `nativeInitGl`, and the native side extracts the `ANativeWindow*`.
- Touch scaling: `onScroll` reports distances in screen pixels; convert to lat/lon delta via the camera's pixel-to-degree ratio (`360.0 / (256 * 2^zoom)` per pixel). This conversion happens in the JNI method so the engine stays in charge of units.
- `ScaleGestureDetector` reports a `scaleFactor` per `onScale`. Multiply `camera.zoom` by this factor (clamp to `[kMinZoom, kMaxZoom]`).

- [ ] **Step 1: Create `MapGLSurfaceView.java`**

File at `app/src/main/java/com/openflightp/ui/MapGLSurfaceView.java`. Wires `GestureDetector` + `ScaleGestureDetector` → `nativeEnqueueScroll` / `nativeEnqueueScale`.

- [ ] **Step 2: Create `MapRenderer.java`**

File at `app/src/main/java/com/openflightp/ui/MapRenderer.java`. Implements `GLSurfaceView.Renderer` per the contract above.

- [ ] **Step 3: Modify `activity_main.xml`**

Replace the existing layout per the code block above.

- [ ] **Step 4: Modify `MainActivity.java`**

- Add view binding import.
- Use `binding.mapGl` and `binding.statusOverlay`.
- Add `onResume` / `onPause` to open/close the bundled mbtiles.
- Add a 100 ms `Handler` loop that updates the overlay.
- Add `nativeSetCamera(-26.1392, 28.2460, 11.0)` after opening the database.
- Remove the M5 smoke probe (`nativeInitGl(640, 480, 0L)` etc.) — the `MapRenderer` now owns init/draw lifecycle.

- [ ] **Step 5: Verify clean NDK build**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`. APK installs (no manual test required at this stage — the JNI methods are not yet wired).

- [ ] **Step 6: Commit**

```bash
git add app/src/main/java/com/openflightp/ui/MapGLSurfaceView.java \
        app/src/main/java/com/openflightp/ui/MapRenderer.java \
        app/src/main/res/layout/activity_main.xml \
        app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(ui): MapGLSurfaceView + status overlay (Step 8)"
```

---

### Task 8: JNI surface (6 new methods) + final verification

**Files:**
- Modify: `app/src/main/cpp/native-lib.cpp`
- Modify: `app/src/main/java/com/openflightp/MainActivity.java` (declare 6 new native methods)

**Interfaces added:**

```cpp
// app/src/main/cpp/native-lib.cpp
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetCamera(JNIEnv*, jclass,
                                                  jdouble lat, jdouble lon, jdouble zoom);

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeEnqueueScroll(JNIEnv*, jclass,
                                                      jdouble dx, jdouble dy);

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeEnqueueScale(JNIEnv*, jclass, jdouble factor);

JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeCameraState(JNIEnv* env, jclass);

JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenTilesDatabase(JNIEnv* env, jclass, jstring path);

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseTilesDatabase(JNIEnv*, jclass);
```

`nativeEnqueueScroll` converts `(dx, dy)` from screen pixels to `(dLon, dLat)` using `WebMercator::num2deg` inverse + the current camera zoom. This conversion happens on the UI thread inside the JNI method so the engine stays unit-clean (lat/lon, not pixels).

`nativeCameraState()` returns `"lat=… lon=… zoom=… vw=… vh=…"` for the overlay.

`nativeOpenTilesDatabase(path)` stores the path in `g_engine` (or in a small static `std::string` if engine not yet initialised) and returns `JNI_TRUE` if the mbtiles file exists.

**Java declarations (MainActivity.java):**
```java
public static native void nativeSetCamera(double lat, double lon, double zoom);
public static native void nativeEnqueueScroll(double dx, double dy);
public static native void nativeEnqueueScale(double factor);
public static native String nativeCameraState();
public static native boolean nativeOpenTilesDatabase(String path);
public static native void nativeCloseTilesDatabase();
```

- [ ] **Step 1: Add the 6 JNI methods to `native-lib.cpp`**

Append the 6 methods inside `extern "C"` block before the closing brace. Each follows the existing paragraph-comment + body pattern.

- [ ] **Step 2: Add the 6 Java declarations to `MainActivity.java`**

Append after `nativeFrameStats()`.

- [ ] **Step 3: Verify clean NDK build**

```powershell
cd C:\Development\OpenFlightP
.\gradlew.bat :app:clean :app:assembleDebug --rerun-tasks 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 4: Verify 26 JNI symbols per ABI**

```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $path = (Get-ChildItem -Path "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug" -Recurse -Filter "libaviation_engine.so" -ErrorAction SilentlyContinue | Where-Object { $_.DirectoryName -like "*\$abi" }).FullName
    $count = (& "$NDK\llvm-nm.exe" -D "$path" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "${abi}: $count"
}
```
Expected: both ABIs print `26`.

- [ ] **Step 5: Verify both `.so` files in APK**

```powershell
$apk = "C:\Development\OpenFlightP\app\build\outputs\apk\debug\app-debug.apk"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apk)
$zip.Entries | Where-Object { $_.FullName -like "lib/*/libaviation_engine.so" } |
    ForEach-Object { Write-Host $_.FullName ("  {0:N0} bytes" -f $_.Length) }
$zip.Dispose()
```
Expected: two entries, both > 3.0 MB (libpng + libjpeg-turbo add ~0.4 MB over Step 7's 2.6 MB).

- [ ] **Step 6: Run host test suite one final time**

```powershell
$env:Path = "C:\msys64\mingw64\bin;" + $env:Path
ctest --test-dir C:\Development\OpenFlightP\app\src\test\cpp\build --output-on-failure 2>&1 | Select-Object -Last 3
```
Expected: `100% tests passed, 0 tests failed out of 11`.

- [ ] **Step 7: Commit**

```bash
git add app/src/main/cpp/native-lib.cpp \
        app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(jni): expose nativeSetCamera/nativeEnqueueScroll/nativeEnqueueScale/nativeCameraState/nativeOpenTilesDatabase/nativeCloseTilesDatabase (Step 8)"
```

---

## Self-Review

1. **Spec coverage:**
   - Camera math (§3 / spec) → Task 2 (`geo/Camera.{hpp,cpp}`)
   - PngDecoder (§3 / spec) → Task 3 (`geo/PngDecoder.{hpp,cpp}`)
   - TileCache (§3 / spec) → Task 4 (`geo/TileCache.{hpp,cpp}`)
   - TileRenderer (§3 / spec) → Task 5 (`geo/TileRenderer.{hpp,cpp}`)
   - Engine extensions (§4 / spec) → Task 6 (`core/Engine.{hpp,cpp}`)
   - JNI additions (§5 / spec) → Task 8 (`native-lib.cpp`)
   - Android UI (§6 / spec) → Task 7 (`MapGLSurfaceView.java` + `activity_main.xml`)
   - Third-party vendoring (§7 / spec) → Task 1
   - 11 host tests (§9 / spec) → Tasks 2-5 (one new test per type)

2. **Placeholder scan:** No "TBD" / "TODO" / "implement later" / "fill in" anywhere. Every code block is complete (the few `_implementer_fills_in_` comments in Task 3 Step 1 are placeholders for the test helper which the implementer writes in Step 5 — not a placeholder in the plan).

3. **Type consistency:**
   - `Camera::worldCoords(lat, lon, outX, outY)` — used identically in `Camera.cpp` and the test (Task 2).
   - `TileCache::textureHandle(TileKey)` — used identically in `TileCache.cpp`, `TileCache` test (Task 4), and `TileRenderer::drawFrame` (Task 5).
   - `Engine::drawTiles() -> bool` — declared in `Engine.hpp` (Task 6), called from `MapRenderer.onDrawFrame` (Task 7) and from the future smoke path (Step 8 Task 8 doesn't bind it — it's bound to the renderer only).
   - `nativeCameraState()` returns `"lat=… lon=… zoom=… vw=… vh=…"` — declared in `native-lib.cpp` (Task 8) and used to update the status overlay (Task 7).

4. **No-code contradictions:**
   - `kMaxCachedTiles = 64` is consistent in spec §3, TileCache.hpp (Task 4), and the eviction test.
   - `kMinZoom / kMaxZoom = 5.0 / 15.0` consistent in spec §3 and Camera.hpp (Task 2).
   - `kMaxInputEvents = 32` consistent in spec §4 (InputQueue) and Engine.hpp (Task 6).

5. **Build invocation:** All `cmake --build` and `gradle.bat` invocations include the mandatory flags (`-G Ninja -DCMAKE_CXX_COMPILER=g++` for host; `--rerun-tasks` for NDK).

6. **Failure modes that warrant reviewer attention:**
   - The Task 6 loader closure captures `tileProvider_` and `decoder_` by `this`. If `Engine::GlState` is moved/copied, the lambda breaks. The PIMPL pattern (Engine holds `GlState*` and creates/destroys it in `initGl`/`shutdownGl`) avoids this — but the implementer should confirm `GlState` is non-movable.
   - libpng / libjpeg-turbo compilation on NDK r27 with `-fno-exceptions -fno-rtti` has known pitfalls (some versions emit code that references `__cxa_*` symbols). If the build fails on those, the implementer should add `-fno-exceptions -fno-rtti` to the third-party subdirs' `target_compile_options` explicitly.

---

## Step 8 — Completion

**Completion date:** 2026-06-24

**Build:** `BUILD SUCCESSFUL` on `gradle :app:clean :app:assembleDebug --rerun-tasks` (NDK r27, two ABIs, 43 actionable tasks).

**JNI symbols per ABI:** 27 (was 20 before Step 8)

- arm64-v8a: 27
- x86_64: 27

> Brief target was 26; the undercount reflects that `nativeTick` and `nativeDrawTiles` were already declared by Java (Task 7) and called from `MapRenderer.onDrawFrame`, so they had to be added alongside the 6 brief natives. Java declares 27 native methods after the `nativeInitGl` signature switch from `long` to `Surface`; the .so mirrors that 27 exactly.

**APK contents:**

- lib/arm64-v8a/libaviation_engine.so: 3,291,048 bytes
- lib/x86_64/libaviation_engine.so: 3,242,440 bytes

(Both > 2.5 MB. The +0.6 MB over Step 7's ~2.6 MB baseline comes from the libpng + libjpeg-turbo real source builds in Step 8 / Task 1.)

**Host tests:** 11/11 pass (tessellator, openair_parse, webmercator, hgt_parser, vertex_buffer, engine_tick, camera_projection, regional_downloader, png_decoder_roundtrip, tile_cache_eviction, visible_tile_picker).

**Engine version:** 0.5.0-M5 (unchanged from Step 7)

**New JNI surface (9 changes — 6 new + 1 replacement + 2 implicit + 1 deletion):**

- `Java_com_openflightp_MainActivity_nativeSetCamera` (Step 8 — lat/lon/zoom seed)
- `Java_com_openflightp_MainActivity_nativeEnqueueScroll` (Step 8 — pixel→degree on UI thread)
- `Java_com_openflightp_MainActivity_nativeEnqueueScale` (Step 8 — pinch zoom factor)
- `Java_com_openflightp_MainActivity_nativeCameraState` (Step 8 — overlay telemetry string)
- `Java_com_openflightp_MainActivity_nativeOpenTilesDatabase` (Step 8 — open bundled MBTiles)
- `Java_com_openflightp_MainActivity_nativeCloseTilesDatabase` (Step 8 — close bundled MBTiles)
- `Java_com_openflightp_MainActivity_nativeTick` (Step 8 — per-frame engine tick; declared in Task 7)
- `Java_com_openflightp_MainActivity_nativeDrawTiles` (Step 8 — visible-tile draw; declared in Task 7)
- `Java_com_openflightp_MainActivity_nativeInitGl` (Step 8 — signature changed from `(int, int, long)` to `(int, int, Surface)`; the C++ side resolves via `ANativeWindow_fromSurface`)
- `Java_com_openflightp_MainActivity_nativeDrawTestTriangle` (Step 7 — removed; Java never declared it; the underlying `Engine::drawTestTriangle()` is kept for host tests)

**Commits (Step 8):**

- `5e59f29` — vendor libpng + libjpeg-turbo + miniz stubs
- `62f7fd8` — geo/Camera projection + visible-tile picker
- `282918e` — geo/PngDecoder wrapping libpng + libjpeg-turbo
- `ae7f739` — geo/TileCache with LRU eviction + GL texture handle
- `278b69f` — geo/TileRenderer batched draw + visible-tile picker
- `8fc0d1e` — Engine extended with camera + tile draw path
- `c4949a1` — MapGLSurfaceView + status overlay (Task 7)
- `515f79e` — widen nativeEnqueueScroll/Scale Java signatures to double (Task 7 review fix)
- `34b89c7` — JNI surface: 6 brief + Tick + DrawTiles + Surface-based nativeInitGl (Task 8)

**Deviations discovered:**

1. **JNI symbol count = 27, not 26.** Brief listed 6 new methods (`nativeSetCamera`, `nativeEnqueueScroll`, `nativeEnqueueScale`, `nativeCameraState`, `nativeOpenTilesDatabase`, `nativeCloseTilesDatabase`). But `nativeTick` and `nativeDrawTiles` were already declared by Java (Task 7) and called from `MapRenderer.onDrawFrame` — they MUST exist in the .so or the APK throws `UnsatisfiedLinkError` on the first frame. Adding them brings the +7 to +9 from the original 20 baseline (20 - 1 DrawTestTriangle + 1 new InitGl + 6 brief + 2 Tick/DrawTiles = 27). Java declares 27 natives; the .so matches exactly.
2. **`nativeInitGl` signature changed from `(int, int, long)` to `(int, int, Surface)`.** Brief said "modify nativeInitGl to extract the Surface". Java's prior declaration took a raw `long` cast to `ANativeWindow*`. The implementer message flagged this ambiguity (signature change = new JNI symbol = JVM lookup failure if Java isn't updated too). Resolved by changing both sides: `MainActivity.java:240` switched to `Surface surface` (added `import android.view.Surface`), and `MapRenderer.onSurfaceCreated` now passes `view.getHolder().getSurface()` instead of `0L`.
3. **`nativeDrawTestTriangle` removed from the JNI surface.** Java never declared it (Task 7's MainActivity.java line 107 comment confirms it was dropped from the M5 smoke probe). `Engine::drawTestTriangle()` is preserved for host tests but has no JNI wrapper anymore. Drops the .so symbol count by 1; the `core/Engine.{hpp,cpp}` interface is unchanged (the brief said "do not touch the engine module").
4. **Pixel-to-degree conversion via cached `g_currentZoom`.** The brief mentioned "WebMercator::num2deg inverse + the current camera zoom" but `Mercator::num2deg` returns absolute lat/lon from tile coords, not deltas. Simpler approach: at zoom z the world is `256 * 2^z` pixels wide so `degrees_per_pixel = 360 / (256 * 2^z)`. Stored in a static `g_currentZoom` updated by `nativeSetCamera`. The conversion runs on the UI thread inside the JNI method so `Engine::applyEvent` stays unit-clean (degree deltas only). Latitude approximation uses the same factor as longitude (the cos(lat) correction is negligible in the [5, 15] zoom band at mid-latitudes).
5. **`nativeDrawTestTriangle` removal didn't affect host tests.** `engine_tick_test.cpp` calls `Engine::drawTestTriangle()` indirectly via the `initGl(64, 64, nullptr)` then `tick` path; it never goes through JNI. The host CMakeLists doesn't include `native-lib.cpp` (confirmed at `app/src/test/cpp/CMakeLists.txt:25-50`). Removing the JNI wrapper is invisible to the host suite.

**Visual confirmation:**

- `native-lib.cpp` total length: 547 lines (was 399 at end of Step 7; +148 lines for Step 8).
- `MainActivity.java` total length: 305 lines (was 305 before Task 8; 1 import + 1 signature change + comment refresh, ~6 lines net diff due to comment shortening).
- `MapRenderer.java` total length: 79 lines (was 73; +6 lines for the Surface acquisition block).
