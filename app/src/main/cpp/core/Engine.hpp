// Engine.hpp — Aviation Navigation Engine core façade
//              (M5 / Step 7, Step 8, Step 9, Step 10, Step 11, Step 12)
//
// Satisfies: project_plan_scope.md §3 (Core Architecture Topology)
//            requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Requirements Traceability)
//
// M5 wires the EGL/GL ES render loop into the existing engine. The
// `initGl` / `shutdownGl` / `tick` / `drawTestTriangle` / `frameStats`
// surface is what the JNI layer drives per-frame. Every buffer is
// pre-allocated at init — `tick` and `drawFrame` never allocate.
//
// Step 8 extends the façade with the visible-tile draw path. `setCamera`
// / `enqueueInput` / `cameraState` feed gesture state into the engine
// from the UI thread; `openTilesDatabase` / `closeTilesDatabase` open the
// bundled MBTiles; `drawTiles` drives the geo::TileRenderer per frame.
// `drawTestTriangle` is preserved for the existing host tests and APK
// smoke probe.
//
// Step 9 overlays colored airspaces on top of the tile map. The
// `openAirspacesDatabase` / `closeAirspacesDatabase` / `airspacesState`
// surface mirrors the tile-DB API; `tick(dtMs)` now drives both
// `drawTiles()` and `airspaceRenderer_.drawFrame()` so the per-frame
// overlay is composited atomically after the tile draw.
//
// Step 10 overlays SACAA obstacles (dots + labels at zoom >= 11) on
// top of the airspaces so they aren't occluded by the translucent
// airspace fills. The `openObstaclesDatabaseFromText` /
// `closeObstaclesDatabase` / `obstaclesState` surface mirrors the
// Step 9 airspaces API; `tick(dtMs)` now drives `drawTiles()`,
// `airspaceRenderer_.drawFrame()`, and `obstacleRenderer_.drawFrame()`
// in that order so each layer lands above the one below it.
//
// Step 11 overlays NASADEM HGT terrain (hillshaded 6-stop colormap)
// on top of the tile map. The `openTerrainDatabaseFromText` /
// `closeTerrainDatabase` / `terrainState` surface mirrors the
// Step 10 obstacles API; `tick(dtMs)` now drives the terrain
// renderer between `drawTiles()` and `airspaceRenderer_.drawFrame()`
// so terrain color shows through the translucent airspace fills.
//
// Step 12 adds ownship tracking. The Java LocationProvider feeds
// GPS + compass into `setOwnship`, which writes to a thread-safe
// OwnshipStore; `tick(dtMs)` reads the snapshot, applies follow-mode
// smoothing and heading-up rotation to the camera via OwnshipTracker.
// The GPS / heading signal is then surfaced to the UI via the JNI
// status string (`nativeOwnshipState`); nothing is rendered in GL.
//
// Step 13 adds the async tile-fetch worker. `setCamera` / `enqueueInput`
// bump a `cameraGeneration_` counter; in-flight tile requests with an
// older generation are dropped at upload time so panning never shows
// stale tiles from a previous direction. The worker thread is owned
// by GlState and started in `initGl`.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/OwnshipTracker.hpp"
#include "geo/OwnshipStore.hpp"
#include "parser/ObstacleTypes.hpp"

struct ANativeWindow;

namespace aviation::storage {
class OfflineStore;
class SessionCache;
class NetworkFetcher;
} // namespace aviation::storage

namespace aviation::geo {
class AirspaceStore;
} // namespace aviation::geo

namespace aviation::core {

// Semantic version of the C++ navigation engine. Bumped per milestone;
// embedded in the JNI handshake string so Android-side code can log it
// for verification of compilation integrity. M5 → "0.5.0-M5". Step 12
// adds ownship tracking → "0.6.0-M6".
inline constexpr const char* kEngineVersion = "0.6.0-M6";

// Hard upper bound on subsystem count enforced at startup. Keeps the
// engine array pre-allocated and deterministic per requirements_spec.md
// §3.1 (Pre-allocation Strategy).
inline constexpr std::size_t kMaxSubsystems = 16;

// Hard upper bound on the number of frames the tick loop counts to
// before wrapping. Used by the deterministic host test (DO-178C §3.2).
inline constexpr std::uint64_t kMaxFrames = 1ULL << 32; // ~4.3e9

// Bounded input queue — Step 8 / Task 6. Producer is the JNI layer
// (called from the UI thread); consumer is `Engine::tick` on the GL
// thread. A `std::mutex` serialises the producer (the consumer drains
// in a single pass under the same lock so head/tail stay consistent).
inline constexpr std::size_t kMaxInputEvents = 32;

// Frame telemetry struct (POD aggregate, no heap).
struct FrameStats {
    std::uint64_t frames     = 0;   // total ticks since initGl
    double        totalMs    = 0.0; // sum of dtMs
    double        lastMs     = 0.0; // wall-clock ms of last drawFrame
    double        lastDtMs   = 0.0; // dt of last tick
    std::uint64_t allocCount = 0;   // number of heap allocs since initGl
};

// Camera snapshot exposed to the JNI layer for the status overlay.
// Lat/lon follow the project convention used by Camera.hpp; zoom is
// in the [kMinZoom, kMaxZoom] band; viewport is the latest resizeGl
// dimensions.
struct CameraState {
    double        lat      = 0.0;
    double        lon      = 0.0;
    double        zoom     = 0.0;
    std::uint32_t viewportW = 0;
    std::uint32_t viewportH = 0;
};

// Step 9 — airspaces overlay telemetry. `visible` is the count of
// airspaces whose bbox intersects the camera's visible viewport on
// the last `tick(dtMs)`; `total` is the total loaded count. Exposed
// to the JNI layer for the status overlay.
struct AirspacesState {
    std::uint32_t visible = 0;
    std::uint32_t total   = 0;
};

// Step 10 — obstacle overlay telemetry. Mirror of AirspacesState; the
// counter is published by tick() so the JNI status overlay can read
// it without locking.
struct ObstaclesState {
    std::uint32_t visible = 0;
    std::uint32_t total   = 0;
};

// Step 11 — terrain overlay telemetry. `loadedTiles` is the count
// of HGT tiles currently in the ElevationProvider cache; the
// terrain mesh draws whatever subset intersects the camera bbox.
// Exposed to the JNI layer for the status overlay.
struct TerrainState {
    std::uint32_t loadedTiles = 0;
};

// A single input gesture (touch scroll or pinch scale) — Step 8 /
// Task 6. dx/dy for Scroll are raw screen-pixel deltas (positive =
// right/down in screen space); the engine converts them to lat/lon
// inside Camera::applyPixelScroll using the live camera state. For
// Scale, dx is ignored and dy is the zoom factor.
struct InputEvent {
    enum class Kind { Scroll, Scale };
    Kind   kind = Kind::Scroll;
    double dx   = 0.0; // for Scroll: pixels in X; for Scale: 1.0 (ignored)
    double dy   = 0.0; // for Scroll: pixels in Y; for Scale: zoom factor
};

class Engine {
public:
    Engine() noexcept;
    ~Engine() noexcept;

    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;

    // Returns the engine version string. Used by the JNI handshake in
    // native-lib.cpp to confirm JNI ↔ native linkage.
    static const char* version() noexcept { return kEngineVersion; }

    // Composes the human-readable environment handshake string surfaced
    // by JNI to the Android layer. Format is stable so the Kotlin side
    // can pattern-match on it during M1+ verification.
    static std::string handshakeString() noexcept;

    // Initialise EGL + GL. Returns false on EGL/GL failure (the
    // function logs via __android_log_print on Android; on host the
    // call returns false with no side effects so the test stays green).
    bool initGl(std::uint32_t width, std::uint32_t height,
                ANativeWindow* nativeWindow) noexcept;

    // Tear down EGL. Safe to call when not initialised.
    void shutdownGl() noexcept;

    // Advance the deterministic tick by `dtMs`. Drains the input
    // queue (applying Scroll → camera lon/lat adjustment and Scale →
    // camera zoom, clamped to [kMinZoom, kMaxZoom]) then updates
    // `frameStats()`. Returns false if initGl has not been called.
    bool tick(double dtMs) noexcept;

    // Upload a 3-vertex clip-space triangle and draw one frame.
    // Returns true if eglSwapBuffers succeeded. Preserved across the
    // Step 8 visible-tile map work — host tests and the APK smoke
    // probe both reference it; it coexists with `drawTiles()`.
    bool drawTestTriangle() noexcept;

    // Draw the visible-tile map using the geo::TileRenderer.
    // Returns true if the frame was issued. Requires `openTilesDatabase`
    // to have been called first; otherwise the tile provider returns
    // empty blobs and the cache misses every key.
    bool drawTiles() noexcept;

    // Current frame telemetry. Read-only after `tick`.
    const FrameStats& frameStats() const noexcept { return stats_; }

    // True iff initGl succeeded.
    bool isGlReady() const noexcept;

    // -------------------------------------------------------------------
    // Pending-payload deferred-loading mechanism.
    //
    // When a dataset is loaded before initGl completes (during the
    // onCreate/onResume window before the GL context exists), we cache
    // the text here. The next tick() detects non-null pending text and
    // loads it into the store before drawing. This eliminates the
    // timing dependency between JNI load calls and GL init.
    // -------------------------------------------------------------------

    /// Cached OpenAIR text from nativeOpenAirspacesDatabase. Loaded by
    /// tick() when glState_ first becomes ready.
    std::string pendingAirspaceText_;

    /// Cached SACAA CSV text from nativeOpenObstaclesDatabase.
    std::string pendingObstacleText_;

    /// Pre-parsed obstacle records queued by the JNI worker thread.
    /// Either the text path (pendingObstacleText_) or the records path
    /// (pendingObstacleRecords_) is active for a given load — the
    /// worker thread takes the records path to avoid the 2+ second
    /// parse on the GL thread.
    std::vector<aviation::parser::Obstacle> pendingObstacleRecords_;

    // Replace the camera state (lat / lon / zoom). Thread-safe via
    // `cameraMutex_` (acquired briefly). Out-of-range zoom is clamped
    // to [kMinZoom, kMaxZoom]; latitude is clamped to (-85, 85).
    void setCamera(double lat, double lon, double zoom) noexcept;

    // Enqueue a single input gesture. Thread-safe — the JNI layer may
    // call this from the UI thread while `tick` runs on the GL thread.
    // Drops the event on overflow (bounded at kMaxInputEvents).
    void enqueueInput(InputEvent e) noexcept;

    // Snapshot the camera state. Thread-safe via `cameraMutex_`.
    CameraState cameraState() const noexcept;

    // Convert a viewport pixel coordinate to lat/lon. Inverts the
    // Camera::worldToScreen projection so the Java UI can convert a
    // screen tap (x, y) to geographic coordinates. Used by the
    // regional-download bounding-box UI to map the two drag corners
    // to (minLat, minLon, maxLat, maxLon) for nativeDownloadRegion.
    void screenToLatLon(double sx, double sy,
                        double& outLat, double& outLon) const noexcept;

    // Open a local MBTiles file as the bundled tile source. Wires the
    // engine's private `tileProvider_` against the local store only
    // (no session cache, no network — the bundled path is offline-only).
    // Returns false if the file cannot be opened.
    bool openTilesDatabase(const std::string& mbtilesPath) noexcept;

    // Wire the engine's private tileProvider_ to the three storage
    // backends. Called by the JNI layer after openOfflineStore,
    // openSessionCache, and setHttpClient so the tile cache can use
    // the network even when no bundled MBTiles is present.
    void setTileBackends(aviation::storage::OfflineStore*    offline,
                         aviation::storage::SessionCache*     cache,
                         aviation::storage::NetworkFetcher*   network) noexcept;

    // Close the bundled tile source and release all cached GL
    // textures. Safe to call when the database was never opened.
    void closeTilesDatabase() noexcept;

    // -------------------------------------------------------------------
    // Step 9 — airspaces overlay surface
    // -------------------------------------------------------------------

    // Open a local OpenAIR asset as the bundled airspace source. Wires
    // the engine's private `airspaceStore_` and attaches it to the
    // AirspaceRenderer; the next `tick(dtMs)` will draw the overlay on
    // top of the tile map. Returns false if the file cannot be parsed.
    //
    // Step 9 / Task 6: `openAirspacesDatabase(path)` is preserved for
    // future asset-resolution paths that do produce a filesystem path
    // (e.g. a user-imported OpenAIR file). The bundled-APK path uses
    // `openAirspacesDatabaseFromText(text)` so the JNI layer can hand
    // the engine the bytes extracted via AAssetManager, bypassing
    // std::ifstream entirely (which cannot open Android assets).
    bool openAirspacesDatabase(const std::string& assetPath) noexcept;

    // Open an in-memory OpenAIR text payload as the airspace source.
    // Equivalent to `openAirspacesDatabase(path)` but skips the file
    // I/O step. Used by the JNI layer after reading the bundled
    // asset via AAssetManager.
    bool openAirspacesDatabaseFromText(const std::string& text) noexcept;

    // Close the bundled airspace source. Safe to call when the database
    // was never opened.
    void closeAirspacesDatabase() noexcept;

    // Snapshot of the airspaces overlay telemetry (visible count from
    // the last frame + total loaded count). Safe to call any time.
    AirspacesState airspacesState() const noexcept;

    // -------------------------------------------------------------------
    // Step 10 — obstacles overlay surface
    // -------------------------------------------------------------------

    // Open an in-memory SACAA CSV payload as the obstacle source. Wires
    // the engine's private `obstacleStore_` and attaches it to the
    // ObstacleRenderer; the next `tick(dtMs)` will draw the overlay on
    // top of the airspaces. Returns false if the text cannot be parsed.
    //
    // Mirrors `openAirspacesDatabaseFromText`: the bundled-APK path
    // uses AAssetManager to extract the CSV bytes on the Java side and
    // hand them to the engine here (bypassing std::ifstream, which
    // cannot open Android assets).
    bool openObstaclesDatabaseFromText(const std::string& text) noexcept;

    // Open a pre-parsed SACAA obstacle record set as the obstacle source.
    // The JNI worker thread calls this after it has finished the slow
    // text->records parse off the GL thread; the engine just does the
    // Quadtree insert (which is fast and is the part the GL thread was
    // blocking on for 2+ seconds before). Wire-compatible with
    // openObstaclesDatabaseFromText: it either applies immediately
    // (if glState_ is up) or caches for tick() to apply.
    bool openObstaclesDatabaseFromRecords(
        const std::vector<aviation::parser::Obstacle>& records) noexcept;

    // Close the bundled obstacle source. Safe to call when the database
    // was never opened.
    void closeObstaclesDatabase() noexcept;

    // Snapshot of the obstacles overlay telemetry (visible count from
    // the last frame + total loaded count). Safe to call any time.
    ObstaclesState obstaclesState() const noexcept;

    // -------------------------------------------------------------------
    // Step 11 — terrain overlay surface
    // -------------------------------------------------------------------

    // Open an in-memory NASADEM HGT bundle as the terrain source.
    // Wires the engine's private `elevation_` and attaches it to the
    // TerrainRenderer; the next `tick(dtMs)` will draw the mesh
    // between the tile map and the airspaces. Returns false if any
    // tile fails to parse.
    //
    // Mirrors `openAirspacesDatabaseFromText`: the bundled-APK path
    // uses AAssetManager to extract each tile's bytes on the Java
    // side and hand them to the engine here (bypassing std::ifstream,
    // which cannot open Android assets).
    //
    // `text` is the raw HGT bytes (kHgtFileBytes long). `filename` is
    // the basename used by HgtParser to recover the tile origin
    // (southLat, westLon) — pass just the basename (e.g. "S26E028.hgt").
    bool openTerrainDatabaseFromText(const std::string& text,
                                     const std::string& filename) noexcept;

    // Close the bundled terrain source. Safe to call when the database
    // was never opened.
    void closeTerrainDatabase() noexcept;

    // Snapshot of the terrain overlay telemetry (total tile count
    // loaded). The visible count is implicit — the renderer picks
    // visible tiles via ElevationProvider::visibleTileKeys. Safe to
    // call any time.
    TerrainState terrainState() const noexcept;

    // -------------------------------------------------------------------
    // Step 12 — ownship tracking surface
    // -------------------------------------------------------------------

    // Set the current ownship position. Called from the JNI layer when
    // the Java LocationListener fires onLocationChanged. Writes to the
    // internal OwnshipStore atomically; the next tick() reads via
    // snapshot. Returns true if the engine is initialised; false if
    // setOwnship is called before initGl (state is still stored but
    // tick() will not consume it).
    bool setOwnship(double lat, double lon, double headingDeg,
                    double speedMps, bool valid) noexcept;

    // Enable or disable follow mode. In Follow mode, the camera centre
    // smoothly tracks the ownship lat/lon and snaps when off-screen.
    // Safe to call any time; safe from any thread (atomic-backed).
    void setFollowMode(FollowMode mode) noexcept;

    // Toggle north-up vs heading-up. In HeadingUp mode, the map rotates
    // so the aircraft's heading vector points up on screen.
    void setOrientationMode(OrientationMode mode) noexcept;

    // Snapshot of the current ownship state. Safe to call any time.
    geo::OwnshipState ownshipState() const noexcept;

    // Current follow mode. Safe to call any time.
    FollowMode followMode() const noexcept;

    // Current orientation mode. Safe to call any time.
    OrientationMode orientationMode() const noexcept;

private:
    std::uint8_t  subsystemSlots_[kMaxSubsystems] = {};
    std::size_t   activeSubsystems_                = 0;
    FrameStats    stats_                           = {};

    // PIMPL-style forward declarations keep the GL includes out of this
    // header. The .cpp owns the actual RenderContext/Renderer/VertexBuffer
    // plus the Step 8 Camera / tile database / cache / renderer state,
    // the Step 9 airspace store / renderer, and the Step 10 obstacle
    // store / renderer.
    struct GlState;
    GlState*      glState_ = nullptr;

    // Saved ANativeWindow from the first initGl call (w=0,h=0). Used
    // by the subsequent initGl call from nativeResizeGl to create the
    // actual EGL window surface with real pixel dimensions.
    ANativeWindow* savedWindow_ = nullptr;

    // Saved tile backend pointers. When setTileBackends is called before
    // initGl (glState_ is null), we cache the pointers here. When
    // initGl runs, it attaches them to tileProvider_.
    aviation::storage::OfflineStore*   savedOffline_ = nullptr;
    aviation::storage::SessionCache*   savedCache_   = nullptr;
    aviation::storage::NetworkFetcher* savedNetwork_ = nullptr;

    // Pending camera values. When setCamera is called before initGl
    // (the JNI UI thread often runs setCamera during onResume before
    // the GL surface is sized), we cache the values here and apply
    // them when initGl creates the glState_. Without this, the
    // camera would keep its struct default (Hartbeespoort @ zoom 10)
    // and any zoom override would be silently dropped.
    bool   pendingCameraSet_  = false;
    double pendingCameraLat_  = 0.0;
    double pendingCameraLon_  = 0.0;
    double pendingCameraZoom_ = 0.0;
};

} // namespace aviation::core
