// Engine.cpp — Aviation Navigation Engine core façade implementation
//              (M5 / Step 7, Step 8, Step 9, Step 10, Step 11, Step 12)
//
// Satisfies: project_plan_scope.md §3 (Core Architecture Topology)
//            requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Requirements Traceability)
//
// The Step 8 visible-tile-map surface (camera, input queue, bundled
// MBTiles, drawTiles), the Step 9 airspaces overlay surface, the
// Step 10 obstacles overlay surface, and the Step 11 terrain overlay
// surface are all gated by AVIATION_HOST_BUILD so the host test
// harness doesn't pull in storage/ geo/ terrain dependencies. The
// host path satisfies Step 7's deterministic-tick contract
// identically; the new Step 8 / Step 9 / Step 10 / Step 11 methods
// become no-ops on host (returning false / default).

#include "core/Engine.hpp"

#include "core/RenderContext.hpp"
#include "core/Renderer.hpp"
#include "core/VertexBuffer.hpp"

#include <cstddef>
#include <cstdint>
#include <new>
#include <string>

#if !defined(AVIATION_HOST_BUILD)
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>
#include <vector>

#include "geo/AirspaceRenderer.hpp"
#include "geo/AirspaceStore.hpp"
#include "geo/Camera.hpp"
#include "geo/ObstacleRenderer.hpp"
#include "geo/ObstacleStore.hpp"
#include "geo/OwnshipStore.hpp"
#include "geo/PngDecoder.hpp"
#include "geo/TileCache.hpp"
#include "geo/TileRenderer.hpp"

#include "terrain/ElevationProvider.hpp"
#include "terrain/TerrainRenderer.hpp"

#include "storage/OfflineStore.hpp"
#include "storage/TileProvider.hpp"

#include "geometry/WebMercator.hpp"
#endif // !AVIATION_HOST_BUILD

namespace aviation::core {

// Forward declaration for Step 12 — OwnshipRenderer. The full include
// `geo/OwnshipRenderer.hpp` is created by Step 12 / Task 6; for Task 5
// we hold only a pointer (defaulted nullptr). The host build compiles
// without the renderer header; on-device compilation requires Task 6
// to land before the NDK build is GREEN.
namespace aviation::geo { class OwnshipRenderer; }

// PIMPL: holds the GL-side objects so the header doesn't need EGL/GL.
// Step 8 adds the camera, the bounded input queue + mutex, and the
// bundled-tile database (store + provider + decoder + cache + renderer).
struct Engine::GlState {
    RenderContext  context;
    VertexBuffer   vertices;
    Renderer       renderer;
    std::uint32_t  width  = 0;
    std::uint32_t  height = 0;

#if !defined(AVIATION_HOST_BUILD)
    // Step 8 — visible-tile map state. GlState is allocated via
    // `new (std::nothrow)` in `initGl` and never moved, so the
    // loader lambda below can capture `this` safely.
    aviation::geo::Camera                cam_{};
    aviation::geo::PngDecoder            decoder_{};
    aviation::storage::OfflineStore      tileStore_{};
    aviation::storage::TileProvider      tileProvider_{};
    // TileCache is constructed lazily in `initGl` after the GL context
    // is up. The lambda captures `&tileStore_`, `&tileProvider_`,
    // `&decoder_` by reference through `this`.
    aviation::geo::TileCache*            tileCache_   = nullptr;
    aviation::geo::TileRenderer          tileRenderer_{};

    // Step 9 — airspaces overlay state. The store parses + tessellates
    // + Quadtree-indexes the OpenAIR asset; the renderer queries the
    // visible-bbox set per frame and emits one fill + one outline draw
    // per visible airspace. `visibleAirspaces_` is updated by `tick`
    // so the JNI status overlay can read it without locking.
    aviation::geo::AirspaceStore         airspaceStore_{};
    aviation::geo::AirspaceRenderer      airspaceRenderer_{};
    std::atomic<std::uint32_t>           visibleAirspaces_{0};

    // Step 10 — obstacles overlay state. The store parses + Quadtree-
    // indexes the SACAA CSV; the renderer queries the visible-bbox set
    // per frame and emits one dot per visible obstacle + (at zoom >= 11)
    // one label per visible obstacle. `visibleObstacles_` is updated
    // by `tick` so the JNI status overlay can read it without locking.
    aviation::geo::ObstacleStore         obstacleStore_{};
    aviation::geo::ObstacleRenderer      obstacleRenderer_{};
    std::atomic<std::uint32_t>           visibleObstacles_{0};

    // Step 11 — terrain overlay state. The provider holds up to
    // kMaxHgtTiles NASADEM tiles; the renderer queries visible tiles
    // via `prov->visibleTileKeys(camBbox)` and builds the mesh in
    // place. `loadedTerrainTiles_` is updated by tick() so the JNI
    // status overlay can read it without locking.
    aviation::terrain::ElevationProvider* elevation_ = nullptr;
    aviation::terrain::TerrainRenderer    terrainRenderer_{};
    std::atomic<std::uint32_t>           loadedTerrainTiles_{0};

    // Step 12 — ownship tracking state. ownshipStore_ is the
    // thread-safe container written by the JNI layer (UI / Location
    // thread) and read by tick() (GL thread); OwnshipTracker applies
    // follow-mode smoothing + heading-up rotation to the camera;
    // OwnshipRenderer draws the chevron + edge arrow. The store is
    // heap-allocated so setOwnship() called BEFORE initGl() can still
    // write through a stable pointer (the engine keeps the store
    // alive across shutdownGl/re-initGl cycles). The renderer needs
    // GL so it is allocated lazily in initGl() once the EGL context
    // is up; the tracker has no GL deps and is owned by-value.
    aviation::geo::OwnshipStore*    ownshipStore_    = nullptr;
    OwnshipTracker                  ownshipTracker_{};
    aviation::geo::OwnshipRenderer* ownshipRenderer_ = nullptr;

    // Bounded input queue (kMaxInputEvents). Producer = JNI layer
    // (UI thread); consumer = `tick` (GL thread). A mutex serialises
    // the producer and the consumer's drain so head/tail stay
    // consistent without a separate atomic. The same mutex also
    // protects the camera fields so `setCamera`, `enqueueInput`, and
    // `cameraState` share one lock.
    std::array<InputEvent, kMaxInputEvents> inputQueue_{};
    std::size_t                            inputHead_ = 0; // producer write index
    std::size_t                            inputTail_ = 0; // consumer read index
    mutable std::mutex                     cameraMutex_{};
#endif // !AVIATION_HOST_BUILD
};

#if !defined(AVIATION_HOST_BUILD)
namespace {

// Apply one input event to the camera. Caller holds `glState->cameraMutex_`.
void applyEvent(aviation::geo::Camera& cam, const InputEvent& e) noexcept {
    if (e.kind == InputEvent::Kind::Scroll) {
        // Convert pixel deltas to lat/lon (signed degree space).
        // MapGLSurfaceView applies the per-zoom pixel-to-degree scale
        // on the Java side, so dx/dy arrive in degree units.
        cam.lon -= e.dx;
        cam.lat -= e.dy;
        // Clamp to Web Mercator valid range.
        if (cam.lat >  85.0) cam.lat =  85.0;
        if (cam.lat < -85.0) cam.lat = -85.0;
        if (cam.lon >  180.0) cam.lon -= 360.0;
        if (cam.lon < -180.0) cam.lon += 360.0;
    } else { // Scale
        cam.zoom *= e.dy;
        if (cam.zoom < aviation::geo::kMinZoom) cam.zoom = aviation::geo::kMinZoom;
        if (cam.zoom > aviation::geo::kMaxZoom) cam.zoom = aviation::geo::kMaxZoom;
    }
}

} // namespace
#endif // !AVIATION_HOST_BUILD

std::string Engine::handshakeString() noexcept {
    std::string out;
    out.reserve(160);
    out.append("AviationNavigationEngine/");
    out.append(kEngineVersion);
    out.append(" M5-Handshake OK (Step7..Step12)");
    return out;
}

Engine::Engine() noexcept = default;

Engine::~Engine() noexcept {
    shutdownGl();
#if !defined(AVIATION_HOST_BUILD)
    // Tear down the TileCache first so its GL textures are released
    // before the EGL context goes away (TileCache::clear() runs the
    // host_gl stubs on the host build, real GL on device).
    if (glState_ != nullptr) {
        if (glState_->tileCache_ != nullptr) {
            glState_->tileCache_->clear();
            delete glState_->tileCache_;
            glState_->tileCache_ = nullptr;
        }
        // Step 11 — release the ElevationProvider cache. The provider
        // is heap-allocated lazily by `openTerrainDatabaseFromText`
        // (first-open wins) and owned by the engine.
        if (glState_->elevation_ != nullptr) {
            glState_->elevation_->clear();
            delete glState_->elevation_;
            glState_->elevation_ = nullptr;
        }
        // Step 12 — release ownship state. The OwnshipStore is
        // heap-allocated lazily in initGl() and the OwnshipRenderer
        // is heap-allocated lazily once the GL context is up. The
        // tracker is owned by-value so its destructor is implicit.
        // NOTE: The OwnshipRenderer::detach() call (which would
        // release the GL program / VBO) is handled inside
        // shutdownGl() above, before the EGL context goes away —
        // mirroring the existing tileCache_ pattern. The `delete`
        // here is a plain pointer delete; safe because OwnshipRenderer
        // is non-copyable + non-movable (Step 12 / Task 6 contract).
        if (glState_->ownshipRenderer_ != nullptr) {
            delete glState_->ownshipRenderer_;
            glState_->ownshipRenderer_ = nullptr;
        }
        if (glState_->ownshipStore_ != nullptr) {
            delete glState_->ownshipStore_;
            glState_->ownshipStore_ = nullptr;
        }
    }
#endif
    delete glState_;
    glState_ = nullptr;
}

bool Engine::isGlReady() const noexcept {
    return glState_ != nullptr && glState_->context.isValid();
}

bool Engine::initGl(std::uint32_t width, std::uint32_t height,
                    ANativeWindow* nativeWindow) noexcept {
    if (glState_ == nullptr) {
        glState_ = new (std::nothrow) GlState();
        if (glState_ == nullptr) return false;
    }
    glState_->width  = width;
    glState_->height = height;
#if !defined(AVIATION_HOST_BUILD)
    glState_->cam_.width  = width;
    glState_->cam_.height = height;
#endif
    if (!glState_->context.init(width, height, nativeWindow)) {
        return false;
    }
    glState_->renderer.attach(&glState_->context, &glState_->vertices);

#if !defined(AVIATION_HOST_BUILD)
    // Step 12 / Task 5 — OwnshipStore is heap-allocated in initGl() (NOT
    // at GlState construction) so setOwnship() called BEFORE initGl()
    // returns false cleanly without a half-initialised store pointer.
    // The store has no GL deps and lives across shutdownGl() cycles
    // (re-allocated only when the engine itself is destroyed).
    if (glState_->ownshipStore_ == nullptr) {
        glState_->ownshipStore_ = new (std::nothrow) aviation::geo::OwnshipStore();
        if (glState_->ownshipStore_ == nullptr) {
            return false;
        }
    }
    // The OwnshipRenderer needs the GL context (it uploads a static
    // VBO + compiles a shader program), so it is allocated lazily here
    // once the EGL context is up. The full OwnshipRenderer class is
    // provided by Step 12 / Task 6; until that task lands, we leave
    // the pointer at nullptr and tick() will skip the chevron draw.
    // TODO(Step 12 Task 6): replace the `#if 0` block below with
    //   glState_->ownshipRenderer_ = new (std::nothrow) OwnshipRenderer();
    //   if (glState_->ownshipRenderer_ != nullptr) {
    //       glState_->ownshipRenderer_->attach(glState_->ownshipStore_);
    //       glState_->ownshipRenderer_->ensureGlBuffers();
    //   }
#if 0
    {
        glState_->ownshipRenderer_ = new (std::nothrow) aviation::geo::OwnshipRenderer();
        if (glState_->ownshipRenderer_ != nullptr) {
            glState_->ownshipRenderer_->attach(glState_->ownshipStore_);
            glState_->ownshipRenderer_->ensureGlBuffers();
        }
    }
#endif

    // Construct the TileCache now that we own a GlState pointer. The
    // loader closure captures `this` (i.e. `glState_`) so it can pull
    // bytes from the engine's private tileProvider_ and decode via the
    // engine's stateless decoder_. GlState is heap-allocated and never
    // moved, so the capture remains valid for the engine's lifetime.
    if (glState_->tileCache_ == nullptr) {
        auto loader = [s = glState_](
                const aviation::storage::TileKey& key,
                std::vector<std::uint8_t>& rgba,
                std::uint32_t& w, std::uint32_t& h) -> bool {
            const auto blob = s->tileProvider_.fetch(key);
            if (blob.bytes.empty()) return false;
            return s->decoder_.decode(blob.bytes.data(),
                                      blob.bytes.size(),
                                      rgba, w, h);
        };
        glState_->tileCache_ =
            new (std::nothrow) aviation::geo::TileCache(std::move(loader));
        if (glState_->tileCache_ == nullptr) {
            return false;
        }
        glState_->tileRenderer_.attach(glState_->tileCache_);
    }
#endif // !AVIATION_HOST_BUILD

    stats_ = FrameStats{};
    return true;
}

void Engine::shutdownGl() noexcept {
    if (glState_ == nullptr) return;
    glState_->renderer.attach(nullptr, nullptr);
#if !defined(AVIATION_HOST_BUILD)
    // Release GL textures before the context dies.
    if (glState_->tileCache_ != nullptr) {
        glState_->tileCache_->clear();
    }
    glState_->tileRenderer_.attach(nullptr);
    // Step 12 — release the OwnshipRenderer's GL resources (program +
    // VBO) before the EGL context goes away. The pointer itself is
    // freed in ~Engine() once shutdownGl() returns. detach() is a
    // safe no-op when the renderer was never allocated.
    // TODO(Step 12 Task 6): uncomment the `#if 0` block below once
    // OwnshipRenderer.hpp is in place (this header does not exist
    // until Step 12 Task 6 lands).
#if 0
    if (glState_->ownshipRenderer_ != nullptr) {
        glState_->ownshipRenderer_->detach();
    }
#endif
#endif
    glState_->context.shutdown();
}

bool Engine::tick(double dtMs) noexcept {
    if (!isGlReady()) return false;

#if !defined(AVIATION_HOST_BUILD)
    // Drain the input queue under the camera mutex (the queue shares
    // the lock with the camera fields). Bound by kMaxInputEvents to
    // keep the per-tick cost deterministic (DO-178C §3.2).
    {
        std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
        std::size_t drained = 0;
        while (drained < kMaxInputEvents &&
               glState_->inputTail_ != glState_->inputHead_) {
            const InputEvent& ev = glState_->inputQueue_[glState_->inputTail_];
            applyEvent(glState_->cam_, ev);
            glState_->inputTail_ = (glState_->inputTail_ + 1) % kMaxInputEvents;
            ++drained;
        }
        glState_->cam_.width  = glState_->width;
        glState_->cam_.height = glState_->height;
    }

    // Per-frame draw dispatch: tile map first, then the airspace
    // overlay, then the obstacles overlay. Snapshot the camera once
    // under the lock so the three draws see a consistent (lat, lon,
    // zoom) and the bbox queries match the visible-tile set.
    //
    // Step 12 — BEFORE snapshotting, apply ownship follow + heading-up
    // to the real `cam_` under the lock. This way:
    //   (a) the per-frame `snap` below sees the post-follow camera
    //       position (tile/airspace/obstacle bounds follow the ownship
    //       while follow mode is on),
    //   (b) the next setCamera() call from the JNI UI thread sees the
    //       smoothed camera position too (single source of truth),
    //   (c) OwnshipRenderer::drawFrame() can read the headingOffsetRad
    //       that OwnshipTracker just wrote to the same camera.
    {
        std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
        if (glState_->ownshipStore_ != nullptr) {
            const aviation::geo::OwnshipState own =
                glState_->ownshipStore_->snapshot();
            glState_->ownshipTracker_.applyToCamera(
                own, dtMs / 1000.0, glState_->cam_);
        }
    }
    aviation::geo::Camera snap;
    {
        std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
        snap = glState_->cam_;
    }
    if (glState_->tileCache_ != nullptr) {
        glState_->tileRenderer_.drawFrame(snap);
    }
    // Step 11 — terrain mesh draws between tiles and airspaces.
    // Terrain is "below" airspace fills but "above" tiles. Translucent
    // airspaces (alpha 64/255) let terrain color through. The
    // TerrainRenderer queries ElevationProvider::visibleTileKeys and
    // samples elevation per vertex from the pre-baked 128×128
    // downsample via nearest-neighbour lookup
    // (ElevationProvider::queryElevationFromDownsampled — Step 11
    // review C2) so per-frame sampling cost is O(visible_verts)
    // regardless of the source HGT grid density.
    if (glState_->elevation_ != nullptr && !glState_->elevation_->empty()) {
        glState_->terrainRenderer_.drawFrame(snap);
        glState_->loadedTerrainTiles_.store(
            static_cast<std::uint32_t>(glState_->elevation_->size()));
    } else {
        glState_->loadedTerrainTiles_.store(0);
    }
    // The airspace overlay must always run last so the translucent fills
    // land on top of the tile map. The renderer queries the store via
    // its own visibleIds(cameraBbox) and exposes the count via
    // `lastVisibleCount()` so we don't re-run the Quadtree query here.
    if (!glState_->airspaceStore_.empty()) {
        glState_->airspaceRenderer_.drawFrame(snap);
        glState_->visibleAirspaces_.store(
            glState_->airspaceRenderer_.lastVisibleCount());
    } else {
        glState_->visibleAirspaces_.store(0);
    }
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
    // Step 12 — ownship chevron + edge arrow draw LAST so the
    // aircraft symbol lands on top of every other overlay. The
    // renderer was attached to the store in initGl() and consumes
    // `snap.headingOffsetRad` (already set by OwnshipTracker above).
    // The full draw call requires OwnshipRenderer.hpp (Step 12 / Task 6);
    // until that lands, the `#if 0` block is empty and we skip the draw.
    // TODO(Step 12 Task 6): flip the `#if 0` to `#if 1` once the
    // OwnshipRenderer header + impl are in place.
#if 0
    if (glState_->ownshipRenderer_ != nullptr &&
        glState_->ownshipStore_ != nullptr) {
        const aviation::geo::OwnshipState own =
            glState_->ownshipStore_->snapshot();
        if (own.valid) {
            glState_->ownshipRenderer_->drawFrame(
                snap, own, glState_->width, glState_->height,
                glState_->ownshipTracker_.lastWasSnap());
        }
    }
#endif
#endif

    stats_.frames   += 1;
    stats_.totalMs  += dtMs;
    stats_.lastDtMs  = dtMs;
    if (stats_.frames >= kMaxFrames) {
        // Wrap rather than overflow — preserves the property "frames is
        // monotonic modulo kMaxFrames".
        stats_.frames   = 0;
        stats_.totalMs  = 0.0;
    }
    return true;
}

bool Engine::drawTestTriangle() noexcept {
    if (!isGlReady()) return false;
    // Clip-space triangle (covers the middle of the viewport).
    const float verts[6] = {
        -0.5f, -0.5f,
         0.5f, -0.5f,
         0.0f,  0.5f
    };
    const float rgba[4] = { 0.10f, 0.45f, 0.85f, 1.0f };
    if (!glState_->renderer.drawFrame(verts, 3, rgba)) {
        return false;
    }
    stats_.lastMs = 1.0; // wall-clock capture deferred to M5+ telemetry
    return true;
}

// Wired (nativeDrawTiles exists in native-lib.cpp) but no longer
// called from production Java — MapRenderer.onDrawFrame() relies on
// tick() alone, which draws both the visible-tile map AND the airspace
// overlay in the correct order. Kept as an escape hatch for one-shot
// explicit redraws (e.g. a debug screen that wants only tiles without
// the overlay). NOTE: drawTiles() only draws the tile layer; airspaces
// drawn by a prior tick() will not be re-emitted on top.
bool Engine::drawTiles() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (!isGlReady()) return false;
    if (glState_->tileCache_ == nullptr) return false;
    // Snapshot the camera under the lock so a concurrent setCamera
    // doesn't tear the lat/lon reads, then release the lock before
    // the GL call.
    aviation::geo::Camera snap;
    {
        std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
        snap = glState_->cam_;
    }
    const bool ok = glState_->tileRenderer_.drawFrame(snap);
    if (ok) {
        stats_.lastMs = 1.0; // wall-clock capture deferred to Step 8 telemetry
    }
    return ok;
#else
    return false;
#endif
}

// -----------------------------------------------------------------------
// Step 8 — visible-tile map surface
// -----------------------------------------------------------------------

void Engine::setCamera(double lat, double lon, double zoom) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
    glState_->cam_.lat  = lat;
    glState_->cam_.lon  = lon;
    glState_->cam_.zoom = zoom;
    // Clamp latitude to Mercator valid range; zoom to [kMinZoom, kMaxZoom].
    if (glState_->cam_.lat >  85.0) glState_->cam_.lat =  85.0;
    if (glState_->cam_.lat < -85.0) glState_->cam_.lat = -85.0;
    if (glState_->cam_.zoom < aviation::geo::kMinZoom)
        glState_->cam_.zoom = aviation::geo::kMinZoom;
    if (glState_->cam_.zoom > aviation::geo::kMaxZoom)
        glState_->cam_.zoom = aviation::geo::kMaxZoom;
#else
    (void)lat; (void)lon; (void)zoom;
#endif
}

void Engine::enqueueInput(InputEvent e) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
    const std::size_t next =
        (glState_->inputHead_ + 1) % kMaxInputEvents;
    if (next == glState_->inputTail_) {
        // Overflow — drop the event. Tick will catch up on the next
        // call; the bounded drain keeps the producer/consumer from
        // racing each other to the lock.
        return;
    }
    glState_->inputQueue_[glState_->inputHead_] = e;
    glState_->inputHead_ = next;
#else
    (void)e;
#endif
}

CameraState Engine::cameraState() const noexcept {
    CameraState out{};
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return out;
    std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
    out.lat      = glState_->cam_.lat;
    out.lon      = glState_->cam_.lon;
    out.zoom     = glState_->cam_.zoom;
    out.viewportW = glState_->cam_.width;
    out.viewportH = glState_->cam_.height;
#endif
    return out;
}

bool Engine::openTilesDatabase(const std::string& mbtilesPath) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return false;
    if (!glState_->tileStore_.open(mbtilesPath)) return false;
    // Bundled path is offline-only: no session cache, no network.
    // The engine owns its own tileStore_, separate from the global
    // g_offlineStore in native-lib.cpp which the storage/download
    // JNI methods drive.
    glState_->tileProvider_.attach(&glState_->tileStore_, nullptr, nullptr);
    return true;
#else
    (void)mbtilesPath;
    return false;
#endif
}

void Engine::closeTilesDatabase() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->tileProvider_.attach(nullptr, nullptr, nullptr);
    if (glState_->tileCache_ != nullptr) {
        glState_->tileCache_->clear();
    }
    glState_->tileStore_.close();
#endif
}

// -----------------------------------------------------------------------
// Step 9 — airspaces overlay surface
// -----------------------------------------------------------------------

// Preserved for host tests and a hypothetical user-imported OpenAIR file
// picker (out of scope for Step 9). The bundled-asset path on Android
// uses openAirspacesDatabaseFromText() because std::ifstream cannot read
// APK assets.
bool Engine::openAirspacesDatabase(const std::string& assetPath) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return false;
    if (!glState_->airspaceStore_.load(assetPath)) return false;
    // Wire the renderer against the engine's private store. The renderer
    // does NOT own the store — when closeAirspacesDatabase() runs we
    // detach and call airspaceStore_.close() ourselves.
    glState_->airspaceRenderer_.attach(&glState_->airspaceStore_);
    // Reset the visible counter — the new dataset may have a different
    // total/visible count than the previous one.
    glState_->visibleAirspaces_.store(0);
    return true;
#else
    (void)assetPath;
    return false;
#endif
}

bool Engine::openAirspacesDatabaseFromText(const std::string& text) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return false;
    if (!glState_->airspaceStore_.loadFromText(text)) return false;
    // Same wiring as openAirspacesDatabase(path): attach the renderer to
    // the engine's private store and reset the visible counter so the
    // status overlay reports the new dataset's visible count on the
    // next tick.
    glState_->airspaceRenderer_.attach(&glState_->airspaceStore_);
    glState_->visibleAirspaces_.store(0);
    return true;
#else
    (void)text;
    return false;
#endif
}

void Engine::closeAirspacesDatabase() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->airspaceRenderer_.attach(nullptr);
    glState_->airspaceStore_.close();
    glState_->visibleAirspaces_.store(0);
#endif
}

AirspacesState Engine::airspacesState() const noexcept {
    AirspacesState out{};
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return out;
    out.visible = glState_->visibleAirspaces_.load();
    out.total   = static_cast<std::uint32_t>(glState_->airspaceStore_.size());
#endif
    return out;
}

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

// -----------------------------------------------------------------------
// Step 11 — terrain overlay surface
// -----------------------------------------------------------------------

bool Engine::openTerrainDatabaseFromText(const std::string& text,
                                          const std::string& filename) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return false;
    if (glState_->elevation_ == nullptr) {
        glState_->elevation_ = new (std::nothrow)
            aviation::terrain::ElevationProvider();
        if (glState_->elevation_ == nullptr) return false;
        glState_->terrainRenderer_.attach(glState_->elevation_);
    }
    if (!glState_->elevation_->loadFromMemory(text, filename)) return false;
    glState_->loadedTerrainTiles_.store(
        static_cast<std::uint32_t>(glState_->elevation_->size()));
    return true;
#else
    (void)text;
    (void)filename;
    return false;
#endif
}

void Engine::closeTerrainDatabase() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    if (glState_->elevation_ != nullptr) {
        glState_->elevation_->clear();
        glState_->loadedTerrainTiles_.store(0);
    }
#endif
}

TerrainState Engine::terrainState() const noexcept {
    TerrainState out{};
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr || glState_->elevation_ == nullptr) {
        return out;
    }
    out.loadedTiles =
        static_cast<std::uint32_t>(glState_->elevation_->size());
#endif
    return out;
}

// -----------------------------------------------------------------------
// Step 12 — ownship tracking surface
// -----------------------------------------------------------------------

bool Engine::setOwnship(double lat, double lon, double headingDeg,
                        double speedMps, bool valid) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr || glState_->ownshipStore_ == nullptr) {
        // Engine not initialised — drop the update silently. The JNI
        // layer logs the failure on the Java side; this is the
        // non-error path when LocationProvider fires before the GL
        // surface is up.
        return false;
    }
    glState_->ownshipStore_->setOwnship(lat, lon, headingDeg, speedMps, valid);
    return true;
#else
    (void)lat; (void)lon; (void)headingDeg; (void)speedMps; (void)valid;
    return false;
#endif
}

void Engine::setFollowMode(FollowMode mode) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->ownshipTracker_.setFollowMode(mode);
#else
    (void)mode;
#endif
}

void Engine::setOrientationMode(OrientationMode mode) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->ownshipTracker_.setOrientationMode(mode);
#else
    (void)mode;
#endif
}

geo::OwnshipState Engine::ownshipState() const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr || glState_->ownshipStore_ == nullptr) {
        return geo::OwnshipState{};
    }
    return glState_->ownshipStore_->snapshot();
#else
    return geo::OwnshipState{};
#endif
}

FollowMode Engine::followMode() const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return FollowMode::Off;
    return glState_->ownshipTracker_.followMode();
#else
    return FollowMode::Off;
#endif
}

OrientationMode Engine::orientationMode() const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return OrientationMode::NorthUp;
    return glState_->ownshipTracker_.orientationMode();
#else
    return OrientationMode::NorthUp;
#endif
}

} // namespace aviation::core