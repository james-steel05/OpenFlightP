# Step 8: Visible Tile Map on Device — Design

> **Status:** Draft, awaiting user review.
> **Milestone:** Post-M5 (the original `build_plan.md` ends at M5; Step 8 is the first "post-spec" implementation step).
> **Goal:** Replace the Step 7 `TextView`-only smoke probe with a real `GLSurfaceView` that renders a pan/zoomable tile map from a bundled MBTiles file, with a small status overlay.

---

## 1. Scope and non-scope

### In scope (Step 8)
- A real Android `GLSurfaceView` hosting the existing `core/Engine` façade.
- A `Camera` C++ type with `(lat, lon, zoom)` projection math (no rotations yet).
- A `TileCache` C++ type holding up to `kMaxCachedTiles = 64` decoded RGBA8 textures with LRU eviction.
- A `PngDecoder` C++ type wrapping `libpng` (and JPEG fallback via `libjpeg-turbo`) that returns a flat `uint8_t` buffer.
- A `TileRenderer` C++ type that picks the visible tiles for the current camera, ensures each is decoded+uploaded, and issues one batched `glDrawElements` call per frame.
- A status overlay `TextView` showing `fps, zoom, lat, lon` updated from `nativeFrameStats()` + `nativeCameraState()`.
- Touch input: pan + pinch zoom via `GestureDetector` + `ScaleGestureDetector`, queued into the engine from the UI thread and consumed on the GL thread.
- Tiles come from a bundled `regional_smoke.mbtiles` (the file already produced by Step 5's `nativeDownloadRegion` smoke call). The MBTiles is opened once on resume, closed on pause.

### Out of scope (deferred to later steps)
- Airspace polygon rendering (Step 9).
- Obstacle markers + proximity alerts (Step 10).
- Terrain shading (Step 11).
- Track-up orientation, text labels, aircraft icon, gesture fling/momentum, accelerometer-driven heading (Step 12+).
- Live network tile fetch at runtime — Step 8 only reads the bundled MBTiles; the existing `NetworkFetcher` + `SessionCache` paths remain wired but unused at this stage.
- Multi-threaded tick or worker-thread tile decode — Step 8 decodes on the GL thread; off-thread decode can be a follow-up.
- `iOS` or any non-Android target.

---

## 2. Architecture overview

```
                ┌──────────────────────────────────────────┐
                │ MainActivity.java                        │
                │  - hosts MapGLSurfaceView                │
                │  - hosts a status TextView overlay       │
                │  - forwards touch → camera queue         │
                └────────────────┬─────────────────────────┘
                                 │ Renderer callbacks
                ┌────────────────▼─────────────────────────┐
                │ MapRenderer (Renderer impl)              │
                │  - onSurfaceCreated → nativeInitGl        │
                │  - onSurfaceChanged  → nativeResizeGl     │
                │  - onDrawFrame       → nativeTick+draw    │
                │  - reads input queue into engine         │
                └────────────────┬─────────────────────────┘
                                 │ JNI (26 symbols, was 20)
                ┌────────────────▼─────────────────────────┐
                │ core/Engine  (extended)                  │
                │  + setCamera(lat, lon, zoom)             │
                │  + enqueueInput(InputEvent)              │
                │  + cameraState() → CameraState           │
                │  + openTilesDatabase(path)               │
                │  + closeTilesDatabase()                  │
                │  + nativeDrawTiles()  (replaces test tri)│
                └────────────────┬─────────────────────────┘
                                 │
        ┌────────────────────────┼────────────────────────┐
        │                        │                        │
┌───────▼──────┐         ┌───────▼──────┐         ┌───────▼──────┐
│ geo/Camera   │         │ geo/Tile     │         │ geo/Png      │
│ (lat/lon/    │◄────────│ Cache (GL    │────────►│ Decoder      │
│  zoom math)  │         │  LRU)        │  RGBA8  │ (libpng +    │
└──────────────┘         └───────┬──────┘         │  libjpeg)    │
                                 │                └──────────────┘
                                 ▼
                       geo/TileRenderer
                       (visible picker + batched draw)
                                 │
                                 ▼
                       storage/TileProvider → OfflineStore
                       (bundled regional_smoke.mbtiles)
```

---

## 3. Components

| Name | Type | What it does | Where |
|---|---|---|---|
| `MapGLSurfaceView` | Java/Kotlin | `GLSurfaceView` subclass. Owns renderer. Forwards gestures into the input queue. | `app/src/main/java/com/openflightp/ui/MapGLSurfaceView.java` |
| `MapRenderer` | Java/Kotlin | `GLSurfaceView.Renderer` impl. Bridges GL thread ↔ engine. | same dir |
| `geo::Camera` | C++ struct | `lat, lon, zoom` → world-space projection. Pure math. | `app/src/main/cpp/geo/Camera.{hpp,cpp}` |
| `geo::TileCache` | C++ class | Bounded LRU of decoded RGBA8 → `GLuint` texture handles. `kMaxCachedTiles = 64`. | `app/src/main/cpp/geo/TileCache.{hpp,cpp}` |
| `geo::PngDecoder` | C++ class | libpng + libjpeg-turbo wrapper → flat RGBA8 buffer + `(w, h)`. | `app/src/main/cpp/geo/PngDecoder.{hpp,cpp}` |
| `geo::TileRenderer` | C++ class | Picks visible tiles, ensures each is decoded+uploaded, issues batched `glDrawElements`. | `app/src/main/cpp/geo/TileRenderer.{hpp,cpp}` |
| `libpng` | third_party | Vendored static lib. | `third_party/libpng/` |
| `libjpeg-turbo` | third_party | Vendored static lib (JPEG is rare in OSM MBTiles but present in some regions). | `third_party/libjpeg-turbo/` |

### `geo::Camera` contract

```cpp
namespace aviation::geo {

struct Camera {
    double lat  = -26.1392;   // South-positive (project convention)
    double lon  =  28.2460;   // East-positive
    double zoom = 11.0;       // OSM slippy-map zoom level
    std::uint32_t width  = 0; // viewport pixels
    std::uint32_t height = 0;

    // For a given (lat, lon), return the world-space (x, y) in [0, 1]
    // tile-grid coordinates. Bounded: zoom in [kMinZoom, kMaxZoom].
    void worldCoords(double lat, double lon, double& x, double& y) const noexcept;
    // Inverse — for picking.
    void latLon(double worldX, double worldY, double& lat, double& lon) const noexcept;
    // Visible-tile set for the current viewport, bounded to 4*4 (zoom <= 13) or 8*4 (zoom 14-15).
    void visibleTiles(std::array<TileKey, 16>& out, std::size_t& n) const noexcept;
};

inline constexpr double kMinZoom = 5.0;
inline constexpr double kMaxZoom = 15.0;
} // namespace aviation::geo
```

### `geo::TileCache` contract

```cpp
namespace aviation::geo {

class TileCache {
public:
    static constexpr std::size_t kMaxCachedTiles = 64;

    // Get-or-load a tile. Calls `loader(key)` on cache miss to fetch
    // decoded RGBA8 pixels. Texture handles are created lazily on first
    // bind (caller's GL context must be current).
    std::uint32_t textureHandle(const storage::TileKey& key,
                                const std::function<bool(const storage::TileKey&,
                                                         std::vector<std::uint8_t>&,
                                                         std::uint32_t& w,
                                                         std::uint32_t& h)>& loader);

    // Drops everything not in `keep` (LRU). O(n).
    void evictExcept(const std::vector<storage::TileKey>& keep);

    // Drop everything. Call on context loss.
    void clear();

    // Total cached texture count (for status display).
    std::size_t size() const noexcept;
};

} // namespace aviation::geo
```

LRU order is tracked in a doubly-linked list; on `textureHandle` miss-and-load, the new node goes to head; on `evictExcept`, nodes not in `keep` are removed from tail.

### `geo::PngDecoder` contract

```cpp
namespace aviation::geo {

class PngDecoder {
public:
    enum class Format { PNG, JPEG };

    // Decode `bytes` to RGBA8. Returns false on parse error.
    // Allocates a fresh `std::vector<uint8_t>` on success (host-test
    // path; on device, called only by the GL thread inside the per-frame
    // loader — not in the hot draw path).
    bool decode(const std::uint8_t* bytes, std::size_t len,
                std::vector<std::uint8_t>& rgbaOut,
                std::uint32_t& widthOut,
                std::uint32_t& heightOut) noexcept;

    // Sniff PNG (89 50 4E 47) vs JPEG (FF D8 FF). Returns
    // Format::Unknown on anything else.
    static Format sniff(const std::uint8_t* bytes, std::size_t len) noexcept;
};

} // namespace aviation::geo
```

`decode` uses libpng with the `png_set_keep_unknown_chunks` + `png_set_expand` + `png_set_strip_16` flags so any depth/colour-space input collapses to 8-bit RGBA. JPEG path is identical via libjpeg-turbo's `tjDecompress2` API (chosen over libjpeg for speed; ABI is the same).

**Exceptions + `-fno-exceptions`:** libpng's default error path is `longjmp`. We set our own `png_set_error_fn` and `png_set_jmp_error_fn` (libjpeg equivalent: `setjmp`/`longjmp` via `setjmp(jmpbuf)` returning from `jpeg_read_header`) so the C++ side just sees a `false` return value. No `try`/`catch` in the engine.

### `geo::TileRenderer` contract

```cpp
namespace aviation::geo {

class TileRenderer {
public:
    // Bind to a cache. Cache must outlive the renderer.
    void attach(TileCache* cache) noexcept;

    // Compose the next frame. The renderer's existing VBO is reused
    // (no per-frame allocation); the draw call is one batched
    // `glDrawElements(GL_TRIANGLES, ..., GL_UNSIGNED_SHORT, ...)` for
    // the visible quad grid.
    //
    // Returns true on success.
    bool drawFrame(const Camera& cam,
                   const std::function<bool(const storage::TileKey&,
                                            std::vector<std::uint8_t>&,
                                            std::uint32_t& w,
                                            std::uint32_t& h)>& loader) noexcept;

private:
    TileCache* cache_ = nullptr;
    // ... VAO, VBO, EBO, shader program ...
};

} // namespace aviation::geo
```

The draw path is a single fullscreen-quad-style 16-tile grid: 4×4 cells of two triangles each, each cell textured with the appropriate `TileCache::textureHandle(key)`. The vertex shader is the existing Step 7 `a_pos → gl_Position`; the fragment shader is updated to sample a tile texture (Step 8 Task 5 writes this).

### `Engine` surface added (Step 8)

```cpp
// core/Engine.hpp
struct CameraState {
    double lat, lon, zoom;
    std::uint32_t viewportW, viewportH;
};
struct InputEvent {
    enum class Kind { Scroll, Scale };
    Kind kind;
    double dx, dy;       // Scroll: pan delta in screen px; Scale: zoom factor
};
void  setCamera(double lat, double lon, double zoom) noexcept;
void  enqueueInput(InputEvent e) noexcept;
CameraState cameraState() const noexcept;
bool  openTilesDatabase(const std::string& mbtilesPath) noexcept;
void  closeTilesDatabase() noexcept;
// New draw entry point — replaces drawTestTriangle as the per-frame call.
bool  drawTiles() noexcept;
```

The `Engine::GlState` PIMPL gets:
- `Camera cam_;`
- `mpsc::Queue<InputEvent, 32> inputQueue_;` (bounded; drops on overflow)
- `storage::OfflineStore tileStore_;` (Step 5 type, repointed to bundled mbtiles)
- `geo::TileCache cache_;`
- `geo::TileRenderer tileRenderer_;`
- `geo::PngDecoder decoder_;` (decoder is stateless; lives in GlState for lifetime)

`Engine::tick(dtMs)` consumes the input queue: `Scroll` adds `(dx, dy)` to `cam_` via a screen-px→lat/lon conversion (uses the existing `WebMercator` inverse); `Scale` multiplies `zoom` and clamps to `[kMinZoom, kMaxZoom]`.

`Engine::drawTiles()` calls `tileRenderer_.drawFrame(cam_, loader)` where `loader` is a lambda that calls `tileStore_.open(path)` once, fetches via `TileProvider::fetch`, decodes via `PngDecoder::decode`, and returns the RGBA8 buffer.

`drawTestTriangle()` is kept (used by host tests and the APK smoke probe) — `drawTiles()` is a new method.

---

## 4. JNI additions (6 new symbols, total 26)

| Symbol | Signature | Purpose |
|---|---|---|
| `nativeSetCamera` | `(jdouble, jdouble, jdouble) -> void` | Initial camera position (lat, lon, zoom). |
| `nativeEnqueueScroll` | `(jdouble dx, jdouble dy) -> void` | Pan from `GestureDetector.onScroll`. |
| `nativeEnqueueScale` | `(jdouble factor) -> void` | Pinch from `ScaleGestureDetector`. |
| `nativeCameraState` | `() -> jstring` | `"lat=… lon=… zoom=… vw=… vh=…"` for the overlay. |
| `nativeOpenTilesDatabase` | `(jstring path) -> jboolean` | Called once on `onResume`. |
| `nativeCloseTilesDatabase` | `() -> void` | Called on `onPause`. |

All 6 use the existing patterns: `JNIEXPORT`, `Java_com_openflightp_MainActivity_nativeXxx`, and read `g_engine` from the file-scope anonymous namespace.

`native-lib.cpp` adds 3 new globals (inside the anonymous namespace, lifetime = process):
- `g_cameraState` (the in-flight `Camera` — actually lives inside `g_engine`; this is just a thread-safe reader? No — `cameraState()` is the reader; no separate global needed)
- No new globals needed. Everything lives in `g_engine`.

---

## 5. Android UI changes

### `activity_main.xml`

```xml
<FrameLayout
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

### `MainActivity.java` changes
- Replace `binding.sampleText` with `binding.mapGl` + `binding.statusOverlay`.
- `onResume` → call `nativeOpenTilesDatabase(offline.getAbsolutePath())` (re-uses the existing offline path; Step 5's regional_smoke.mbtiles is written there by the existing smoke call in `onCreate`).
- `onPause` → call `nativeCloseTilesDatabase()`.
- A `Choreographer.FrameCallback` (or `Handler.postDelayed` at 100 ms) reads `nativeCameraState()` + `nativeFrameStats()` and updates the overlay.
- Remove the test-triangle probe (`gl=…`, `fs=…`).
- Keep the storage and parser smoke probes; they remain cheap and confirm the rest of the engine is alive.

### `MapGLSurfaceView` (new)
- Subclass of `GLSurfaceView`.
- Constructor: `setEGLContextClientVersion(3)`, `setRenderer(new MapRenderer(this))`, `setRenderMode(RENDERMODE_WHEN_DIRTY)` (or `CONTINUOUSLY` for FPS, but we let the engine decide via `tick`).
- `onTouchEvent` forwards to a `GestureDetector` + `ScaleGestureDetector` which call `nativeEnqueueScroll` / `nativeEnqueueScale`.

### `MapRenderer` (new)
- `onSurfaceCreated` → `nativeInitGl(getWidth(), getHeight(), /* surface from GLSurfaceView */)`.
- `onSurfaceChanged` → `nativeResizeGl(w, h)`.
- `onDrawFrame` → `nativeTick(16.67)` + `nativeDrawTiles()`.
- Constructor takes the view so it can pull `nativeSetCamera` from the activity's resume.

Note: passing the `ANativeWindow*` from a `GLSurfaceView`'s underlying `Surface` requires `SurfaceHolder.getSurface()` and a NDK helper. Step 8 Task 7 will use the documented `Surface::getNativeWindow()` pattern (NDK `android/native_window_jni.h`).

---

## 6. Build / dependency changes

### Third-party
- `third_party/libpng/` — vendored, version 1.6.43. Static lib, no zlib dependency (we vendor miniz instead, which is in `third_party/miniz/`).
- `third_party/libjpeg-turbo/` — vendored, version 3.0.3. Static lib, no external deps.
- `third_party/miniz/` — vendored, version 1.2.8. Static lib, single-C-file.
- Each ships its own `CMakeLists.txt` consumed by the NDK build's `add_subdirectory()`.

### `app/src/main/cpp/CMakeLists.txt` changes
- `add_subdirectory(../../../../third_party/libpng ...)` and same for libjpeg-turbo + miniz.
- `find_library(png-lib png)`, `find_library(jpeg-lib jpeg)`, `find_library(miniz-lib miniz)`.
- `target_link_libraries(aviation_engine ${png-lib} ${jpeg-lib} ${miniz-lib})`.
- `ENGINE_SOURCES` globs `geo/*.cpp` (new directory: `Camera`, `TileCache`, `PngDecoder`, `TileRenderer`).
- `target_include_directories` adds the third_party include paths.

### Host build (`app/src/test/cpp/CMakeLists.txt`)
- `geo/Camera.cpp` and `geo/PngDecoder.cpp` are host-testable (pure math, no GL).
- `geo/TileCache.cpp` and `geo/TileRenderer.cpp` need a GL stub. We extend the Step 6/7 host-build pattern: define `AVIATION_HOST_BUILD=1` and gate the GL parts with `#if !defined(AVIATION_HOST_BUILD)`, then provide a `gl_host_stub.cpp` for the GL functions called from non-GL paths (e.g., `glGenTextures` returns a fake handle).
- Add 4 new host tests:
  - `camera_projection_test`: feed a known `(lat, lon, zoom)` to `worldCoords`, check the result matches the expected tile-grid coord.
  - `tile_cache_eviction_test`: insert 65 tiles into a cache sized 64, verify LRU drop.
  - `png_decoder_roundtrip_test`: encode a known RGBA8 image as PNG, decode it, hash the result bytes, compare.
  - `visible_tile_picker_test`: for 4 known camera positions, assert the 16-tile visible set.

Total host tests: 7 (current) + 4 (new) = 11.

---

## 7. Task decomposition (8 tasks, subagent-driven)

| # | Task | Commit gate | Verifies |
|---|---|---|---|
| 1 | Vendor `libpng` + `libjpeg-turbo` + `miniz` (third_party CMake glue) | clean NDK build with new subdirs linked | NDK build still passes; no symbol count change |
| 2 | `geo/Camera.{hpp,cpp}` + host test | 8/7 host tests | math correct, no allocations |
| 3 | `geo/PngDecoder.{hpp,cpp}` + host test | 9/7 host tests | PNG roundtrip byte-exact, JPEG path stubbed |
| 4 | `geo/TileCache.{hpp,cpp}` + host test (with GL stub) | 10/7 host tests | LRU eviction count correct |
| 5 | `geo/TileRenderer.{hpp,cpp}` (replaces Step 7 triangle path) + host test | 11/7 host tests | visible-tile picker correct |
| 6 | Extend `core/Engine` + `core/Renderer` to dispatch `drawTiles()` instead of triangle | clean NDK build | 20 JNI symbols (no change yet) |
| 7 | `MapGLSurfaceView` + `MapRenderer` + `activity_main.xml` + `MainActivity` changes | APK installs | UI surface present |
| 8 | JNI surface (6 new methods) + final verification | 26 JNI symbols/ABI, 11/7 host tests | all gates green |

---

## 8. Testing strategy

### Host tests (11/11)
- 7 existing (carry forward from Step 7)
- 4 new (above)

### NDK build
- `gradle :app:clean :app:assembleDebug --rerun-tasks` → `BUILD SUCCESSFUL`
- 26 `Java_com_openflightp_*` symbols per ABI (was 20, +6 new)
- Both `.so` files in APK, expected size 3.0-3.5 MB (was 2.6 MB; +0.4 MB for libpng + libjpeg-turbo + new C++ code)

### Manual device test
- Install on emulator. Verify:
  - Tiles render in a 4×4 grid centered on FAGC.
  - Pinch zoom shows new tiles fading in / old tiles fading out.
  - Drag pans smoothly.
  - Status overlay updates with `fps, lat, lon, zoom`.
  - No GL errors in logcat.

---

## 9. Constraints (binding)

- C++20 with `-fno-exceptions -fno-rtti`. NO `try`/`catch`/`throw`/`dynamic_cast` in engine code.
- DO-178C DAL D: all loops bounded, all pools pre-allocated, zero per-frame allocations on the hot draw path. `TileCache` and `Renderer`'s VBO/EBO are pre-allocated at first use; the input queue is bounded to 32 events and drops on overflow.
- libpng + libjpeg-turbo linked STATICALLY so the `.so` is self-contained.
- The hot per-frame path (`drawTiles`) does NO decoding. Decoding only happens when a tile is first needed; the loader is called from `TileCache::textureHandle` (cache miss), which is a one-time cost per tile per camera sweep.
- All host-testable C++ has zero GL/EGL dependencies in the host build.
- Naming: `Java_com_openflightp_MainActivity_nativeXxx` (camelCase after `native`).
- No `__android_log_print` calls in the new JNI methods.
- Touch input: standard `GestureDetector` + `ScaleGestureDetector`; no fling/momentum in Step 8.

---

## 10. Open questions (resolved in the design above, listed for traceability)

- **`kMaxCachedTiles = 64`?** — Yes. With a 4×4 visible grid at zoom 11, plus 12 tiles per zoom level for the 4 adjacent zoom levels, 64 covers the working set for any single camera sweep.
- **PNG or JPEG primary?** — PNG is primary (most MBTiles), JPEG via libjpeg-turbo is the rare fallback.
- **Touch model** — `GestureDetector` (pan) + `ScaleGestureDetector` (pinch). No fling in this step.
- **Multi-threaded tile decode** — No. Decode happens on the GL thread inside the cache-miss path; if it becomes a bottleneck in Step 9+ we can move it to a worker.

---

## 11. Spec self-review

- **Placeholder scan:** No `TBD`/`TODO`/vague requirements. Every component has a contract, every API is named, every threshold is a constant.
- **Internal consistency:** Architecture diagram ↔ component table ↔ JNI table ↔ task decomposition all reference the same symbols. `drawTestTriangle` is preserved (host tests + smoke probe), `drawTiles` is new.
- **Scope check:** Tiles-only is correctly bounded; airspaces/obstacles/terrain/track-up are explicitly deferred. Step 8 is shippable on its own.
- **Ambiguity check:** All magic numbers (zoom range, cache size, queue depth) are named constants in §3 / §9. The C++ API surface is fully specified.

**Reviewer flags to address in the plan (writing-plans phase):**
- Confirm `libpng` version (1.6.43 latest stable as of 2026-06-24).
- Confirm `libjpeg-turbo` version (3.0.3 latest stable).
- Decide whether to vendor `miniz` (chosen) or use Android NDK's bundled zlib (alternative; vendoring chosen for host-build self-containment).
- The `ANativeWindow*` extraction from `GLSurfaceView`'s underlying `Surface` is non-trivial — the plan must specify `Surface::getNativeWindow()` from `android/native_window_jni.h` and the JNI wiring (call into `Java_com_openflightp_MapGLSurfaceView_*` to fetch the window on the GL thread, NOT from `onSurfaceCreated` directly).
