// Engine.cpp — Aviation Navigation Engine core façade implementation
//              (M5 / Step 7, Step 8, Step 9, Step 10, Step 12)
//
// Satisfies: project_plan_scope.md §3 (Core Architecture Topology)
//            requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Requirements Traceability)
//
// The Step 8 visible-tile-map surface (camera, input queue, bundled
// MBTiles, drawTiles), the Step 9 airspaces overlay surface, and the
// Step 10 obstacles overlay surface are all gated by
// AVIATION_HOST_BUILD so the host test harness doesn't pull in
// storage/ geo dependencies. The host path satisfies Step 7's
// deterministic-tick contract identically; the new Step 8 /
// Step 9 / Step 10 methods become no-ops on host (returning false
// / default).

#include "core/Engine.hpp"

#include "core/RenderContext.hpp"

#if defined(AVIATION_HOST_BUILD)
#include "test_helpers.hpp"
#endif
#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#endif
#include "core/Renderer.hpp"
#include "core/VertexBuffer.hpp"

#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <vector>

#include <cmath>
#include <cstring>

#if !defined(AVIATION_HOST_BUILD)
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>
#include <vector>

#include "geo/AerodromeRenderer.hpp"
#include "geo/AerodromeStore.hpp"
#include "geo/AirspaceRenderer.hpp"
#include "geo/AirspaceStore.hpp"
#include "geo/Camera.hpp"
#include "geo/FlightPlanRenderer.hpp"
#include "geo/FlightPlanStore.hpp"
#include "geo/NavaidRenderer.hpp"
#include "geo/NavaidStore.hpp"
#include "geo/ObstacleRenderer.hpp"
#include "geo/ObstacleStore.hpp"
#include "geo/OwnshipRenderer.hpp"
#include "geo/OwnshipStore.hpp"
#include "geo/OwnshipIconAtlas.hpp"
#include "geo/PngDecoder.hpp"
#include "geo/SdfAtlas5x7.hpp"
#include "geo/TileCache.hpp"
#include "geo/TileFetchQueue.hpp"
#include "geo/TileFetchWorker.hpp"
#include "geo/TileRenderer.hpp"

#include "storage/OfflineStore.hpp"
#include "storage/SessionCache.hpp"
#include "storage/TileProvider.hpp"

// Global tile backend singletons declared in native-lib.cpp.
// These are set up in onCreate (openOfflineStore, openSessionCache,
// setHttpClient) before initGl is called, so they are valid for the
// entire lifetime of the engine.
extern aviation::storage::OfflineStore    g_offlineStore;
extern aviation::storage::SessionCache    g_sessionCache;
extern aviation::storage::NetworkFetcher  g_networkFetcher;

#include "geometry/Quadtree.hpp"
#include "geometry/WebMercator.hpp"
#endif // !AVIATION_HOST_BUILD

namespace aviation::core {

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
    // Step 13 — async tile fetch. The queue is the GL/worker bridge;
    // the worker is the off-GL-thread that drains it. The TileCache
    // holds a non-owning pointer to the queue (constructed in initGl
    // after we own a GlState pointer) and never touches the worker
    // directly. The camera generation is bumped on every setCamera /
    // applyEvent so panning-cancelled entries are dropped at upload.
    aviation::geo::TileFetchQueue*       tileQueue_   = nullptr;
    aviation::geo::TileFetchWorker*      tileWorker_  = nullptr;
    // TileCache is constructed lazily in `initGl` after the GL context
    // is up. The cache takes a pointer to tileQueue_ + decoder_.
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

// Phase 2 — aerodromes overlay state. Same shape as the obstacles
    // block: store parses + Quadtree-indexes the OPMX-derived CSV,
    // renderer queries the visible-bbox set per frame and emits one
    // shape (square for AD, circle for HP) per visible facility.
    // `visibleAerodromes_` is updated by tick() so the JNI status
    // overlay can read it without locking.
    aviation::geo::AerodromeStore         aerodromeStore_{};
    aviation::geo::AerodromeRenderer      aerodromeRenderer_{};
    std::atomic<std::uint32_t>           visibleAerodromes_{0};

    // Phase E — navaids (VOR / DME / NDB) overlay state. Same
    // shape as the aerodromes block: store parses + Quadtree-
    // indexes the OFMX-derived CSV, renderer queries the visible-
    // bbox set per frame and emits one compass-rose + Ident label
    // per visible navaid. `visibleNavaids_` is updated by tick() so
    // the JNI status overlay can read it without locking. The
    // navaid label path also reuses the SDF atlas above — the
    // renderer gets its atlas pointer attached in tick() right
    // after the aerodrome label path.
    aviation::geo::NavaidStore            navaidStore_{};
    aviation::geo::NavaidRenderer         navaidRenderer_{};
    std::atomic<std::uint32_t>           visibleNavaids_{0};

    // Flight plan overlay state. The store holds the full in-memory
    // list of plans (small — tens at most); the renderer draws the
    // active one (line + squares). Wired together in initGl.
    aviation::geo::FlightPlanStore       flightPlanStore_{};
    aviation::geo::FlightPlanRenderer    flightPlanRenderer_{};
    std::atomic<std::uint32_t>           visibleFlightPlanPoints_{0};

    // Phase 2 follow-up — pre-baked SDF atlas (256x256 RGBA8) for
    // aerodrome labels. Bytes arrive via Engine::openSdfAtlasFromBytes
    // (called from the JNI worker thread) and are handed to
    // sdfAtlas_.setData() on the GL thread inside tick(). The renderer
    // calls ensureGlUploaded() lazily on its first drawFrame, so no
    // GL calls happen on the worker thread. The atlas is stored
    // by-value so it survives shutdownGl/re-initGl cycles and so the
    // renderer's pointer stays valid across those cycles.
    aviation::geo::SdfAtlas5x7           sdfAtlas_;

    // Step 12 (resumed) — ownship icon (textured quad). Bytes arrive
    // via Engine::openOwnshipIconFromBytes (called from the JNI
    // worker thread) as a raw PNG byte stream. The GL thread's
    // tick() decodes them via PngDecoder and hands the resulting
    // RGBA8 to ownshipIconAtlas_.setData(). The OwnshipRenderer
    // calls ensureGlUploaded() lazily on its first drawFrame, so
    // no GL calls happen on the worker thread. The atlas is
    // stored by-value (like sdfAtlas_) so it survives
    // shutdownGl/re-initGl cycles and so the renderer's pointer
    // stays valid across those cycles.
    aviation::geo::OwnshipIconAtlas      ownshipIconAtlas_{};

    // Step 12 — ownship tracking state. ownshipStore_ is the
    // thread-safe container written by the JNI layer (UI / Location
    // thread) and read by tick() (GL thread); OwnshipTracker applies
    // follow-mode smoothing + heading-up rotation to the camera;
    // OwnshipRenderer draws the diamond + forward pip. The store is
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
//
// We do NOT bump the tile-fetch generation on every pan event. A 60 Hz
// pan would otherwise invalidate all 25 in-flight tiles each frame, so
// they get dropped at publish time and the user sees a blank map until
// the next still moment. The in-flight set naturally follows the
// camera: as the visible 5x5 window shifts, the new tiles are enqueued
// and the off-screen ones are evicted from the LRU at the cap (64).
// Tiles that ARE in-flight and get re-needed after a small pan are
// already enqueued — the dedupe map in TileFetchQueue keeps them alive.
//
// The generation is still bumped on a programmatic setCamera (e.g. GPS
// follow-mode jumping the camera to a new region) — see setCamera().
// That's the only place a pan "cancels" the old view.
void applyEvent(aviation::geo::Camera& cam, const InputEvent& e,
                aviation::geo::TileFetchQueue* /*tileQueue*/) noexcept {
    if (e.kind == InputEvent::Kind::Scroll) {
        // e.dx, e.dy are raw screen-pixel deltas (positive = right/down).
        // The Camera handles the pixel-to-degree conversion, including
        // the Mercator cos(lat) factor for vertical panning so the
        // ownship icon stays locked to GPS as the camera moves.
        cam.applyPixelScroll(e.dx, e.dy);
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
    if (glState_ != nullptr) {
        // Step 13 — stop the tile-fetch worker BEFORE freeing the
        // queue it drains. The worker holds a raw pointer to the
        // queue, so deleting the queue while the worker is mid-call
        // is a use-after-free. requestStop() sets the stop flag and
        // join() blocks until the worker has exited its run loop.
        if (glState_->tileWorker_ != nullptr) {
            glState_->tileWorker_->requestStop();
            glState_->tileWorker_->join();
            delete glState_->tileWorker_;
            glState_->tileWorker_ = nullptr;
        }
        if (glState_->tileQueue_ != nullptr) {
            delete glState_->tileQueue_;
            glState_->tileQueue_ = nullptr;
        }
        // Tear down the TileCache first so its GL textures are released
        // before the EGL context goes away (TileCache::clear() runs the
        // host_gl stubs on the host build, real GL on device).
        if (glState_->tileCache_ != nullptr) {
            glState_->tileCache_->clear();
            delete glState_->tileCache_;
            glState_->tileCache_ = nullptr;
        }
        // Step 12 — release ownship state. The OwnshipStore is
        // heap-allocated lazily in initGl() and the OwnshipRenderer
        // is heap-allocated lazily once the GL context is up. The
        // tracker is owned by-value so its destructor is implicit.
        // NOTE: The OwnshipRenderer::detach() call (which would
        // release the GL program + VBO) is handled inside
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
    __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                        "initGl ENTRY: w=%u h=%u win=%p",
                        width, height, (void*)nativeWindow);
    if (glState_ == nullptr) {
        glState_ = new (std::nothrow) GlState();
        if (glState_ == nullptr) {
            __android_log_print(ANDROID_LOG_ERROR, "AviationEngineJNI",
                                "initGl: GlState allocation failed");
            return false;
        }
    }
    glState_->width  = width;
    glState_->height = height;
#if !defined(AVIATION_HOST_BUILD)
    glState_->cam_.width  = width;
    glState_->cam_.height = height;
#endif
    // When either dimension is 0 (first call before the surface has real
    // pixels), skip ALL EGL setup entirely. The context was never initialized
    // (display_=0, isValid()=false), so we simply save the window and
    // return. The subsequent resize call will do the full init from a clean
    // state. We return true so nativeInitGl returns true and the latch
    // counts down, and so isGlReady() is true when resizeGl calls initGl.
    if (width == 0 || height == 0) {
        savedWindow_ = nativeWindow; // save for resize
        __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                            "initGl: zero-dim defer to resize");
        return true;
    }
    // Use the saved window if none was passed (resize path).
    ANativeWindow* win = nativeWindow != nullptr ? nativeWindow : savedWindow_;
    if (!glState_->context.init(width, height, win)) {
        __android_log_print(ANDROID_LOG_ERROR, "AviationEngineJNI",
                            "initGl: context.init FAILED");
        return false;
    }
    __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                        "initGl: context.init OK");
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
            __android_log_print(ANDROID_LOG_ERROR, "AviationEngineJNI",
                                "initGl: ownshipStore_ allocation FAILED");
            return false;
        }
        __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                            "initGl: ownshipStore_ allocated");
    }
    // The OwnshipRenderer needs the GL context (it uploads a static
    // VBO + compiles a shader program), so it is allocated lazily here
    // once the EGL context is up. Step 12 / Task 6 — OwnshipRenderer
    // class is now in place; allocate it and bind the engine's
    // private ownshipStore_ to it.
    // Guarded against re-entry: on EGL context loss (orientation change,
    // surface destruction) shutdownGl detaches the renderer's GL
    // resources but the pointer is left for ~Engine to delete. A
    // subsequent initGl must not overwrite the pointer without
    // releasing it, or the previous renderer's GL handles leak.
    if (glState_->ownshipRenderer_ == nullptr) {
        glState_->ownshipRenderer_ = new (std::nothrow) aviation::geo::OwnshipRenderer();
        if (glState_->ownshipRenderer_ != nullptr) {
            glState_->ownshipRenderer_->attach(glState_->ownshipStore_);
            glState_->ownshipRenderer_->attachIconAtlas(&glState_->ownshipIconAtlas_);
            glState_->ownshipRenderer_->ensureGlBuffers();
        }
    } else {
        // Re-entry: the previous instance is still bound. The engine
        // is responsible for calling shutdownGl() before initGl() on
        // EGL context loss, which detaches the GL resources; we
        // re-attach and re-upload here so the renderer is usable
        // against the new EGL context.
        glState_->ownshipRenderer_->attach(glState_->ownshipStore_);
        glState_->ownshipRenderer_->attachIconAtlas(&glState_->ownshipIconAtlas_);
        glState_->ownshipRenderer_->ensureGlBuffers();
        // Step 12 fixup — re-upload the four overlay renderers' GL
        // state against the new EGL context. shutdownGl() detached
        // (zeroed) the cached program/VAO/VBO handles on each renderer
        // so the EGL context could die safely; without re-uploading
        // here, the next drawFrame() per renderer would still see
        // stale handles from the dead context and glUseProgram /
        // glDrawArrays would silently no-op, leaving the framebuffer
        // at the window background (beige) instead of tile imagery +
        // overlays. Each call is a no-op on the first init because
        // their ensureGl*() methods early-return when the handles
        // are still non-zero.
        glState_->airspaceRenderer_.ensureGlBuffers();
        glState_->obstacleRenderer_.ensureGlResources();
        glState_->aerodromeRenderer_.ensureGlResources();
        glState_->navaidRenderer_.ensureGlResources();
    }

    // Construct the TileCache now that we own a GlState pointer. The
    // cache holds a non-owning pointer to the queue + decoder; the
    // worker drives the queue. GlState is heap-allocated and never
    // moved, so the pointers remain valid for the engine's lifetime.
    if (glState_->tileCache_ == nullptr) {
        // Attach the backends that were cached before initGl (called from
        // onCreate when glState_ was null). If already attached (e.g. from
        // a subsequent onResume), attach is idempotent.
        if (savedOffline_ != nullptr || savedCache_ != nullptr || savedNetwork_ != nullptr) {
            glState_->tileProvider_.attach(savedOffline_, savedCache_, savedNetwork_);
            savedOffline_ = nullptr;
            savedCache_   = nullptr;
            savedNetwork_ = nullptr;
        }
        // Step 13 — construct the queue + worker once. The worker is
        // single-threaded; it drains the queue, fetches via the
        // engine's tileProvider_, and publishes decoded RGBA back to
        // the queue. The cache then uploads whatever is ready on
        // each frame via flushReady().
        if (glState_->tileQueue_ == nullptr) {
            glState_->tileQueue_ = new (std::nothrow) aviation::geo::TileFetchQueue();
            if (glState_->tileQueue_ == nullptr) {
                return false;
            }
        }
        if (glState_->tileWorker_ == nullptr) {
            glState_->tileWorker_ = new (std::nothrow) aviation::geo::TileFetchWorker();
            if (glState_->tileWorker_ == nullptr) {
                return false;
            }
            if (!glState_->tileWorker_->start(
                        glState_->tileQueue_, &glState_->decoder_)) {
                // start() returns false if the queue or decoder is
                // null. We just allocated both, so the only other way
                // for this to fail is OOM. Drop the worker; the cache
                // still works (it just enqueues forever and the GL
                // thread sees only 0-handle misses).
                delete glState_->tileWorker_;
                glState_->tileWorker_ = nullptr;
            }
        }
        glState_->tileCache_ =
            new (std::nothrow) aviation::geo::TileCache(
                glState_->tileQueue_, &glState_->decoder_);
        if (glState_->tileCache_ == nullptr) {
            return false;
        }
        glState_->tileRenderer_.attach(glState_->tileCache_);
    } else {
        // Re-entry after EGL context loss. shutdownGl() called
        // tileRenderer_.attach(nullptr) (so the renderer would not
        // touch a dead cache through its old handle), and detached
        // the GL handles. It also joined the tile-fetch worker (so
        // no tiles would be in flight while the EGL context was
        // being torn down). We must re-attach the cache here so the
        // renderer has a target to draw and the next ensureGlBuffers
        // can re-upload against the new EGL context — AND we must
        // restart the worker, otherwise the cache stays empty
        // forever (no fetcher, every textureHandle() returns 0,
        // every visible tile is skipped in drawFrame, the framebuffer
        // stays at the clear color = black).
        glState_->tileRenderer_.attach(glState_->tileCache_);
        if (glState_->tileWorker_ != nullptr &&
            !glState_->tileWorker_->isRunning()) {
            // Worker was joined in shutdownGl; join() resets started_
            // so start() can spin a fresh thread on the same queue +
            // decoder. Clear the queue's stop flag first so the new
            // thread's first tryClaim() succeeds instead of returning
            // false forever. The cache's pointer to the queue is
            // unchanged — only the worker thread needs a fresh life.
            __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                                "initGl: restarting tile-fetch worker");
            if (glState_->tileQueue_ != nullptr) {
                glState_->tileQueue_->resetStop();
            }
            glState_->tileWorker_->start(
                glState_->tileQueue_, &glState_->decoder_);
        }
    }

    // Apply the pending camera values if setCamera was called before
    // initGl (the JNI UI thread often runs setCamera during onResume
    // before the GL surface is sized). Without this, the camera would
    // keep its struct default (-30.5595, 22.9375 @ zoom 10) and any
    // zoom override would be silently dropped.
    if (pendingCameraSet_) {
        glState_->cam_.lat  = pendingCameraLat_;
        glState_->cam_.lon  = pendingCameraLon_;
        glState_->cam_.zoom = pendingCameraZoom_;
        // Clamp latitude to Mercator valid range; zoom to [kMinZoom, kMaxZoom].
        if (glState_->cam_.lat >  85.0) glState_->cam_.lat =  85.0;
        if (glState_->cam_.lat < -85.0) glState_->cam_.lat = -85.0;
        if (glState_->cam_.zoom < aviation::geo::kMinZoom)
            glState_->cam_.zoom = aviation::geo::kMinZoom;
        if (glState_->cam_.zoom > aviation::geo::kMaxZoom)
            glState_->cam_.zoom = aviation::geo::kMaxZoom;
        pendingCameraSet_ = false;
    }
#endif // !AVIATION_HOST_BUILD

    __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                        "initGl: FULL INIT COMPLETE");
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
    // Step 13 — stop the tile-fetch worker. The worker might be
    // mid-call into the Java HttpClient; requestStop just sets the
    // stop flag, the worker checks `stopped()` at the top of its
    // loop. join() blocks until it exits. We do this BEFORE the EGL
    // context goes away so any in-flight JNI call completes on a
    // valid JNIEnv (the worker attached the thread at start).
    if (glState_->tileWorker_ != nullptr) {
        glState_->tileWorker_->requestStop();
        glState_->tileWorker_->join();
    }
    // Step 12 — release the OwnshipRenderer's GL resources (program +
    // VBO) before the EGL context goes away. The pointer itself is
    // freed in ~Engine() once shutdownGl() returns. detach() is a
    // safe no-op when the renderer was never allocated.
    if (glState_->ownshipRenderer_ != nullptr) {
        glState_->ownshipRenderer_->detach();
    }
    // Forget cached GL handles on the overlay renderers so the next
    // initGl re-uploads them against the new EGL context. Without
    // this, the renderers would silently keep stale handles from the
    // dead context and the GL draw calls would produce a black
    // framebuffer. See TileRenderer::detach() and the corresponding
    // methods on the other renderers.
    glState_->tileRenderer_.detach();
    glState_->airspaceRenderer_.detach();
    glState_->obstacleRenderer_.detach();
    glState_->aerodromeRenderer_.detach();
    glState_->navaidRenderer_.detach();
    // Step 12 (resumed) — release the ownship icon texture (also
    // GL-owned) before the EGL context goes away. The atlas is
    // by-value so the bytes survive across shutdownGl/re-initGl.
    glState_->ownshipIconAtlas_.release();
#endif
    glState_->context.shutdown();
}

bool Engine::tick(double dtMs) noexcept {
    if (!isGlReady()) return false;

#if !defined(AVIATION_HOST_BUILD)
    // Flush any pending dataset texts that arrived before initGl completed.
    // When glState_ is still null the JNI layer cached the text; the next
    // tick after initGl drains the cache so the renderer sees the data.
    if (!pendingAirspaceText_.empty() && glState_ != nullptr) {
        glState_->airspaceStore_.loadFromText(pendingAirspaceText_);
        glState_->airspaceRenderer_.attach(&glState_->airspaceStore_);
        glState_->visibleAirspaces_.store(0);
        pendingAirspaceText_.clear();
    }
    if (!pendingObstacleText_.empty() && glState_ != nullptr) {
        glState_->obstacleStore_.loadFromText(pendingObstacleText_);
        glState_->obstacleRenderer_.attach(&glState_->obstacleStore_);
        glState_->visibleObstacles_.store(0);
        pendingObstacleText_.clear();
    }
    if (!pendingObstacleRecords_.empty() && glState_ != nullptr) {
        glState_->obstacleStore_.loadFromRecords(pendingObstacleRecords_);
        glState_->obstacleRenderer_.attach(&glState_->obstacleStore_);
        glState_->visibleObstacles_.store(0);
        pendingObstacleRecords_.clear();
        pendingObstacleRecords_.shrink_to_fit();
    }
    // Phase 2 — drain cached aerodrome CSV the same way.
    if (!pendingAerodromeText_.empty() && glState_ != nullptr) {
        glState_->aerodromeStore_.loadFromText(pendingAerodromeText_);
        glState_->aerodromeRenderer_.attach(&glState_->aerodromeStore_);
        glState_->visibleAerodromes_.store(0);
        pendingAerodromeText_.clear();
    }
    // Phase E — drain cached navaid CSV. Same contract as the
    // aerodrome path: cache the text on the worker thread, drain on
    // the next tick() once glState_ is up. The renderer's SDF-atlas
    // pointer is attached lazily below (right after the aerodrome
    // attach) so the navaid label path can use the same atlas.
    if (!pendingNavaidText_.empty() && glState_ != nullptr) {
        glState_->navaidStore_.loadFromText(pendingNavaidText_);
        glState_->navaidRenderer_.attach(&glState_->navaidStore_);
        glState_->visibleNavaids_.store(0);
        pendingNavaidText_.clear();
    }
    // Flight plan — the store + renderer are value members of
    // GlState, so the renderer just needs a one-time attach when
    // glState_ comes up. Done here so all overlay wiring is in one
    // place; tick() drives the actual draw.
    if (glState_ != nullptr) {
        glState_->flightPlanRenderer_.attach(&glState_->flightPlanStore_);
    }
    // Phase 2 follow-up — first-time wire of the renderer's SDF-atlas
    // pointer. The renderer holds a non-owning pointer to the
    // engine's glState_->sdfAtlas_, which lives across the entire
    // engine lifetime (it's a value member of GlState). We attach
    // it lazily the first time we have a glState_ to avoid a
    // startup-order coupling between the renderer ctor and the
    // atlas ctor. The atlas bytes are drained below; this call
    // only stores the pointer.
    if (glState_ != nullptr) {
        glState_->aerodromeRenderer_.attachSdfAtlas(&glState_->sdfAtlas_);
        glState_->navaidRenderer_.attachSdfAtlas(&glState_->sdfAtlas_);
        glState_->obstacleRenderer_.attachSdfAtlas(&glState_->sdfAtlas_);
    }
    // Phase 2 follow-up — drain cached SDF atlas bytes. The actual
    // glTexImage2D upload happens later on the GL thread inside
    // AerodromeRenderer::drawLabels() via sdfAtlas_.ensureGlUploaded()
    // (lazy init: first frame, never on the JNI worker thread).
    if (!pendingSdfAtlas_.empty() && glState_ != nullptr) {
        glState_->sdfAtlas_.setData(
            reinterpret_cast<const std::uint8_t*>(pendingSdfAtlas_.data()),
            pendingSdfAtlas_.size());
        pendingSdfAtlas_.clear();
        pendingSdfAtlas_.shrink_to_fit();
    }

    // Step 12 (resumed) — drain the ownship icon bytes. Decode the
    // PNG on the GL thread (the asset is small, ~10 KB, and decoded
    // exactly once per session). The result is handed to
    // ownshipIconAtlas_.setData(), which is a memcpy (no GL). The
    // actual glTexImage2D happens later, lazily, in
    // OwnshipRenderer::drawFrame() -> ownshipIconAtlas_.ensureGlUploaded().
    if (!pendingOwnshipIcon_.empty() && glState_ != nullptr) {
        std::vector<std::uint8_t> rgba;
        std::uint32_t w = 0;
        std::uint32_t h = 0;
        __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                            "ownship icon drain: %zu bytes pending",
                            pendingOwnshipIcon_.size());
        if (glState_->decoder_.decode(
                reinterpret_cast<const std::uint8_t*>(pendingOwnshipIcon_.data()),
                pendingOwnshipIcon_.size(), rgba, w, h)) {
            const bool ok = glState_->ownshipIconAtlas_.setData(rgba.data(), w, h);
            __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                                "ownship icon drain: decoded %u x %u, setData %s",
                                w, h, ok ? "OK" : "FAILED");
        } else {
            __android_log_print(ANDROID_LOG_WARN, "AviationEngine",
                                "ownship icon drain: PNG decode FAILED");
        }
        pendingOwnshipIcon_.clear();
        pendingOwnshipIcon_.shrink_to_fit();
    }

    // Drain the input queue under the camera mutex (the queue shares
    // the lock with the camera fields). Bound by kMaxInputEvents to
    // keep the per-tick cost deterministic (DO-178C §3.2).
    {
        std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
        std::size_t drained = 0;
        while (drained < kMaxInputEvents &&
               glState_->inputTail_ != glState_->inputHead_) {
            const InputEvent& ev = glState_->inputQueue_[glState_->inputTail_];
            // Step 13 — pass the tile queue so applyEvent can bump the
            // camera generation. Bumping on every event keeps the
            // ready queue lean: a flurry of small pans (typical of
            // finger drags) only uploads tiles for the most recent
            // direction.
            applyEvent(glState_->cam_, ev, glState_->tileQueue_);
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
    //       smoothed camera position too (single source of truth).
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
    // The airspace overlay must always run last so the translucent fills
    // land on top of the tile map. The renderer queries the store via
    // its own visibleIds(cameraBbox) and exposes the count via
    // `lastVisibleCount()` so we don't re-run the Quadtree query here.
    if (!glState_->airspaceStore_.empty()
        && layerEnabled(LayerId::Airspace)) {
        // ponytail: temporary diagnostic — confirm the airspace draw
        // branch is entered and what the renderer reports. Remove once
        // the first-run airspace bug is fixed.
        static int tickN = 0;
        if (tickN < 3) {
            const auto& r = glState_->airspaceRenderer_;
            __android_log_print(ANDROID_LOG_INFO, "Engine",
                "diag tick #%d: branch=entered empty=%d layerOn=%d "
                "fillProg=%u outProg=%u fillPosLoc=%d outPosLoc=%d "
                "fillColorLoc=%d lastVisible=%u",
                tickN,
                glState_->airspaceStore_.empty() ? 1 : 0,
                layerEnabled(LayerId::Airspace) ? 1 : 0,
                r.fillProg(), r.outProg(),
                r.fillPosLoc(), r.outPosLoc(),
                r.fillColorLoc(), r.lastVisibleCount());
            ++tickN;
        }
        glState_->airspaceRenderer_.drawFrame(snap);
        glState_->visibleAirspaces_.store(
            glState_->airspaceRenderer_.lastVisibleCount());
    } else {
        // ponytail: temporary diagnostic — log when the gate is closed.
        static int skipN = 0;
        if (skipN < 3) {
            __android_log_print(ANDROID_LOG_INFO, "Engine",
                "diag tick #%d: branch=SKIPPED empty=%d layerOn=%d",
                skipN,
                glState_->airspaceStore_.empty() ? 1 : 0,
                layerEnabled(LayerId::Airspace) ? 1 : 0);
            ++skipN;
        }
        glState_->visibleAirspaces_.store(0);
    }
    // The obstacle overlay must run LAST so the dots + labels land on
    // top of the airspaces (which themselves overlay the tile map).
    // The renderer queries the store via its own visibleIds(cameraBbox)
    // and exposes the count via `lastVisibleCount()` so we don't
    // re-run the Quadtree query here.
    //
    // We do NOT gate this on layerEnabled(Obstacles) — the master
    // switch is a "shortcut" that bulk-toggles all 9 per-type bits
    // (see FilterSidePanel), but the per-type mask inside the store
    // is the actual visibility gate. visibleIds() returns an empty
    // list when no type bit matches, so a fully-masked-off store
    // still produces zero draw work and zero visible count.
    if (!glState_->obstacleStore_.empty()) {
        glState_->obstacleRenderer_.drawFrame(snap);
        glState_->visibleObstacles_.store(
            glState_->obstacleRenderer_.lastVisibleCount());
    } else {
        glState_->visibleObstacles_.store(0);
    }
    // Phase 2 — aerodrome markers. Aerodromes (AD) draw a blue
    // tick-circle, helistops (HP) draw a green tick-circle with a
    // white "H" — the renderer picks the colour from per-record
    // type. Draws on top of the obstacles so named facilities are
    // visible even when an obstacle dot happens to coincide with
    // the same screen pixel.
    //
    // AD and HP share a single draw call. We gate the call on
    // EITHER layer being on so the user can hide one without
    // losing the other. The per-type mask (set via
    // setAerodromeTypeFilter) lives in the store and filters
    // individual records inside visibleIds — same pattern as
    // Obstacles / Navaids.
    if (!glState_->aerodromeStore_.empty()) {
        if (layerEnabled(LayerId::Aerodromes)
            || layerEnabled(LayerId::Helistops)) {
            glState_->aerodromeRenderer_.drawFrame(snap);
        }
        glState_->visibleAerodromes_.store(
            glState_->aerodromeRenderer_.lastVisibleCount());
    } else {
        glState_->visibleAerodromes_.store(0);
    }
    // Phase E — navaid compass roses + Ident labels. Draws on top of
    // the aerodrome markers so VORs overlay airports that share a
    // lat/lon (e.g. JSV at FAOR). The renderer internally sorts by
    // type (VOR vs NDB) and runs two passes (rose then label).
    //
    // Same "master is a shortcut" rationale as Obstacles above —
    // visibleIds() is gated by the per-type mask, so we just need
    // to make sure the renderer runs and the per-type filter takes
    // care of the rest.
    if (!glState_->navaidStore_.empty()) {
        glState_->navaidRenderer_.drawFrame(snap);
        glState_->visibleNavaids_.store(
            glState_->navaidRenderer_.lastVisibleCount());
    } else {
        glState_->visibleNavaids_.store(0);
    }
    // Flight plan overlay — drawn on top of the aerodromes /
    // navaids so the pink line + squares are the topmost visual
    // when the user is actively planning a route. The renderer
    // self-skips if no plan is active or the plan has < 2 points.
    if (!glState_->flightPlanStore_.empty()) {
        glState_->flightPlanRenderer_.drawFrame(snap);
        glState_->visibleFlightPlanPoints_.store(
            glState_->flightPlanRenderer_.lastVisibleCount());
    } else {
        glState_->visibleFlightPlanPoints_.store(0);
    }
    // Step 12 (resumed) — draw the ownship diamond on top of every
    // overlay. The renderer projects ownship to screen and skips the
    // draw when the ownship is off-screen or invalid. No edge arrow
    // (the camera auto-recenters in FOLLOW mode; the diamond simply
    // disappears in FREE mode until the user pans back).
    if (glState_->ownshipRenderer_ != nullptr && glState_->ownshipStore_ != nullptr
        && layerEnabled(LayerId::Ownship)) {
        const aviation::geo::OwnshipState own =
            glState_->ownshipStore_->snapshot();
        glState_->ownshipRenderer_->drawFrame(
            glState_->cam_, own,
            static_cast<std::uint32_t>(glState_->width),
            static_cast<std::uint32_t>(glState_->height));
    }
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
    if (glState_ == nullptr) {
        // Cache the camera values — they'll be applied when initGl
        // creates glState_->cam_ (after the GL context is up).
        pendingCameraSet_  = true;
        pendingCameraLat_  = lat;
        pendingCameraLon_  = lon;
        pendingCameraZoom_ = zoom;
        return;
    }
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
    // Step 13 — bump the camera generation so any in-flight tile
    // requests enqueued at the prior camera position are dropped at
    // upload time. (The JNI layer calls setCamera from setLocation /
    // onResume; without the bump the worker could deliver tiles for
    // a previous position into the current view.)
    if (glState_->tileQueue_ != nullptr) {
        glState_->tileQueue_->bumpGeneration();
    }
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

void Engine::screenToLatLon(double sx, double sy,
                            double& outLat, double& outLon) const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) {
        outLat = 0.0;
        outLon = 0.0;
        return;
    }
    std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
    glState_->cam_.screenToLatLon(sx, sy, outLat, outLon);
#else
    (void)sx;
    (void)sy;
    outLat = 0.0;
    outLon = 0.0;
#endif
}

void Engine::latLonToScreen(double lat, double lon,
                            double& outSx, double& outSy) const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) {
        outSx = 0.0;
        outSy = 0.0;
        return;
    }
    std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
    glState_->cam_.worldToScreen(lat, lon, outSx, outSy);
#else
    (void)lat;
    (void)lon;
    outSx = 0.0;
    outSy = 0.0;
#endif
}

// Cone-only isotropic projection: see Camera::worldToScreenIsotropic
// for the math rationale. On device, identical threading pattern to
// Engine::latLonToScreen above. Returns (0, 0) in host-build mode so
// host-side tests stay trivially correct.
void Engine::latLonToScreenIsotropic(
        double lat, double lon,
        double& outSx, double& outSy) const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) {
        outSx = 0.0;
        outSy = 0.0;
        return;
    }
    std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
    glState_->cam_.worldToScreenIsotropic(lat, lon, outSx, outSy);
#else
    (void)lat;
    (void)lon;
    outSx = 0.0;
    outSy = 0.0;
#endif
}

std::size_t Engine::obstaclesInBbox(
    double minLat, double maxLat,
    double minLon, double maxLon,
    std::vector<ObstacleInfo>& out) const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    out.clear();
    if (glState_ == nullptr) return 0;
    // Per-type filter reads atomically inside ObstacleStore; no
    // need to lock. The store is owned by GlState which outlives
    // every JNI tick.
    std::vector<std::uint32_t> ids;
    glState_->obstacleStore_.visibleIds(
        aviation::geometry::Bounds<double>{minLat, maxLat, minLon, maxLon},
        ids);
    out.reserve(ids.size());
    for (std::uint32_t id : ids) {
        const auto& rec = glState_->obstacleStore_.record(id);
        ObstacleInfo info;
        info.id    = id;
        info.latDD = rec.latDD;
        info.lonDD = rec.lonDD;
        // SACAA file splits ground elevation (elevM = SiteELEVm)
        // and structure height (heightM = HGTm) across two columns;
        // the obstacle top in metres MSL is their sum. The CSV also
        // ships the precomputed ELEVm / ELEVft columns but we read
        // the components so the same code handles other OpenAir-style
        // sources that don't pre-sum.
        info.heightMSLFt = (rec.elevM + rec.heightM) * 3.28084;
        out.push_back(info);
    }
    return out.size();
#else
    (void)minLat; (void)maxLat; (void)minLon; (void)maxLon;
    (void)out;
    return 0;
#endif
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

void Engine::setTileBackends(aviation::storage::OfflineStore*    offline,
                             aviation::storage::SessionCache*     cache,
                             aviation::storage::NetworkFetcher*   network) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) {
        // Cache the pointers — they'll be attached when initGl creates
        // tileProvider_ (after the GL context is up).
        savedOffline_ = offline;
        savedCache_   = cache;
        savedNetwork_ = network;
        return;
    }
    glState_->tileProvider_.attach(offline, cache, network);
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
    // If glState_ is not ready yet, cache the text for tick() to flush.
    // This decouples the JNI load call (on the UI thread) from the
    // GL init (on the GL thread) — no CountDownLatch needed.
    if (glState_ == nullptr) {
        pendingAirspaceText_ = text;
        return true;
    }
    if (!glState_->airspaceStore_.loadFromText(text)) return false;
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
    // If glState_ is not ready yet, cache the text for tick() to flush.
    if (glState_ == nullptr) {
        pendingObstacleText_ = text;
        return true;
    }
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

bool Engine::openObstaclesDatabaseFromRecords(
    const std::vector<aviation::parser::Obstacle>& records) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Mirror openObstaclesDatabaseFromText: if the GL state is not
    // ready yet, cache the records and let the next tick() apply them
    // once initGl has wired the store + renderer.
    if (glState_ == nullptr) {
        pendingObstacleRecords_ = records;
        return true;
    }
    if (!glState_->obstacleStore_.loadFromRecords(records)) return false;
    glState_->obstacleRenderer_.attach(&glState_->obstacleStore_);
    glState_->visibleObstacles_.store(0);
    return true;
#else
    (void)records;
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

bool Engine::setOwnshipAltitude(double altitudeMSLFt) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr || glState_->ownshipStore_ == nullptr) {
        return false;
    }
    glState_->ownshipStore_->setOwnshipAltitude(altitudeMSLFt);
    return true;
#else
    (void)altitudeMSLFt;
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

// ---------------------------------------------------------------------
// Filter surface — layer / per-class visibility
// ---------------------------------------------------------------------
//
// The orchestrator in tick() reads layerMask_ via layerEnabled() and
// short-circuits each draw call. Per-type masks (obstacles / navaids)
// are stored on the relevant Store objects (see ObstacleStore +
// NavaidStore); we just write through to the stores here. The
// visibility surface is purely advisory before initGl — tick() will
// pick the change up on the next frame anyway.

void Engine::setLayerEnabled(LayerId layer, bool enabled) noexcept {
    const auto bit = static_cast<std::uint32_t>(layer);
    if (bit >= 32u) return;
    std::uint32_t cur = layerMask_.load(std::memory_order_relaxed);
    std::uint32_t next;
    do {
        next = enabled ? (cur | (1u << bit)) : (cur & ~(1u << bit));
        if (next == cur) return;
    } while (!layerMask_.compare_exchange_weak(
        cur, next, std::memory_order_relaxed));
}

bool Engine::layerEnabled(LayerId layer) const noexcept {
    const auto bit = static_cast<std::uint32_t>(layer);
    if (bit >= 32u) return true;
    return (layerMask_.load(std::memory_order_relaxed) & (1u << bit)) != 0u;
}

void Engine::setLayerMask(std::uint32_t mask) noexcept {
    // Mask off the high bits — only the 6 real layers exist.
    layerMask_.store(mask & 0x3Fu, std::memory_order_relaxed);
}

std::uint32_t Engine::layerMask() const noexcept {
    return layerMask_.load(std::memory_order_relaxed);
}

void Engine::setObstacleTypeFilter(std::uint32_t mask) noexcept {
    obstacleTypeMask_.store(mask, std::memory_order_relaxed);
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ != nullptr) {
        glState_->obstacleStore_.setTypeFilter(mask);
    }
#endif
}

void Engine::setAerodromeTypeFilter(std::uint32_t mask) noexcept {
    aerodromeTypeMask_.store(mask, std::memory_order_relaxed);
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ != nullptr) {
        glState_->aerodromeStore_.setTypeFilter(mask);
    }
#endif
}

void Engine::setNavaidTypeFilter(std::uint32_t mask) noexcept {
    navaidTypeMask_.store(mask, std::memory_order_relaxed);
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ != nullptr) {
        glState_->navaidStore_.setTypeFilter(mask);
    }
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

// -----------------------------------------------------------------------
// Phase 2 — aerodrome overlay surface
// -----------------------------------------------------------------------

bool Engine::openAerodromesDatabaseFromText(const std::string& text) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Mirror openObstaclesDatabaseFromText: cache the text if glState_
    // is not ready yet so the next tick() applies it.
    if (glState_ == nullptr) {
        pendingAerodromeText_ = text;
        return true;
    }
    if (!glState_->aerodromeStore_.loadFromText(text)) return false;
    // Wire the renderer against the engine's private store. The
    // renderer does NOT own the store — closeAerodromesDatabase() does
    // the detach + close.
    glState_->aerodromeRenderer_.attach(&glState_->aerodromeStore_);
    glState_->visibleAerodromes_.store(0);
    return true;
#else
    (void)text;
    return false;
#endif
}

bool Engine::openAerodromesDatabaseFromRecords(
    const std::vector<aviation::parser::Aerodrome>& records) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) {
        // The records path is used by the JNI worker thread. Cache
        // the records in `pendingAerodromeText_` after serialising —
        // we re-parse on the next tick so the parsing cost stays on
        // the GL thread. For the small dataset (~460 rows) this is
        // sub-millisecond; the records-path async overhead is wasted
        // work for the aerodromes. The text path is preferred.
        std::string text;
        text.reserve(records.size() * 64);
        text.append("ICAO,Name,Type,LatDD,LonDD,ElevFt\n");
        for (const auto& r : records) {
            text.append(r.icao);
            text.push_back(',');
            text.append(r.name);
            text.push_back(',');
            text.append(r.type);
            text.push_back(',');
            text.append(std::to_string(r.latDD));
            text.push_back(',');
            text.append(std::to_string(r.lonDD));
            text.push_back(',');
            text.append(std::to_string(r.elevFt));
            text.push_back('\n');
        }
        pendingAerodromeText_ = std::move(text);
        return true;
    }
    if (!glState_->aerodromeStore_.loadFromRecords(records)) return false;
    glState_->aerodromeRenderer_.attach(&glState_->aerodromeStore_);
    glState_->visibleAerodromes_.store(0);
    return true;
#else
    (void)records;
    return false;
#endif
}

void Engine::closeAerodromesDatabase() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->aerodromeRenderer_.attach(nullptr);
    glState_->aerodromeStore_.close();
    glState_->visibleAerodromes_.store(0);
#endif
}

AerodromesState Engine::aerodromesState() const noexcept {
    AerodromesState out{};
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return out;
    out.visible = glState_->visibleAerodromes_.load();
    out.total   = static_cast<std::uint32_t>(glState_->aerodromeStore_.size());
#endif
    return out;
}

bool Engine::nearestAerodrome(double sx, double sy,
                              NearestAerodromeResult& out) const noexcept {
    out = NearestAerodromeResult{};
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return false;
    if (glState_->aerodromeStore_.empty()) return false;
    if (glState_->width == 0u || glState_->height == 0u) return false;

    // Hold the camera mutex for the screenToLatLon + Quadtree walk
    // (the store is touched by tick() in the same window). The
    // per-record re-projection below is read-only on the camera and
    // does not need the lock.
    double tapLat = 0.0, tapLon = 0.0;
    std::vector<std::uint32_t> candidates;
    candidates.reserve(16);
    aviation::geo::Camera camCopy{};
    {
        std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
        // Step 1: inverse-projection (sx, sy) -> (lat, lon) honours
        // headingOffsetRad — the same code path nativeScreenToLatLon
        // uses.
        glState_->cam_.screenToLatLon(sx, sy, tapLat, tapLon);
        // Step 2: convert a 40 px tap radius to a degree radius at the
        // current zoom. We use the same per-axis pxPerSlippyUnit
        // factor as applyPixelScroll (Phase 1 fix), and include the
        // cos(lat) Mercator correction for the Y path.
        const int zi = static_cast<int>(std::floor(glState_->cam_.zoom + 1e-9));
        if (zi < 0 || zi > 30) return false;
        const double scale = static_cast<double>(1ULL << zi);
        const double pxPerSlippyUnitX = scale * static_cast<double>(glState_->width)  / 4.0;
        const double pxPerSlippyUnitY = scale * static_cast<double>(glState_->height) / 4.0;
        constexpr double kPi = 3.14159265358979323846;
        const double cosLat = std::cos(glState_->cam_.lat * (kPi / 180.0));
        const double safeCosLat = (std::fabs(cosLat) < 1e-6) ? 1e-6 : cosLat;
        constexpr double kRadiusPx = 40.0;
        const double radiusDegLon = kRadiusPx * 360.0 / pxPerSlippyUnitX;
        const double radiusDegLat = kRadiusPx * 360.0 * safeCosLat / pxPerSlippyUnitY;
        // Sanity clamp — the Quadtree's SA frame is +/- 9 deg in lat
        // and +/- 8.5 deg in lon; a 40-px tap at any reasonable zoom
        // is well within that.
        if (radiusDegLat > 5.0) return false;
        if (radiusDegLon > 5.0) return false;
        const aviation::geometry::Bounds<double> range{
            tapLat - radiusDegLat, tapLat + radiusDegLat,
            tapLon - radiusDegLon, tapLon + radiusDegLon,
        };
        // Step 3: walk the Quadtree. `nearestInRadius` returns up to
        // maxOut ids; 16 is plenty for a 40-px radius.
        glState_->aerodromeStore_.nearestInRadius(range, candidates, 16);
        // Snapshot the camera so the per-record re-projection below
        // does not need the lock.
        camCopy = glState_->cam_;
    }
    if (candidates.empty()) return false;

    // Step 4: re-project each candidate to screen and pick the
    // closest by pixel distance. worldToScreen honours
    // headingOffsetRad and uses the height-based Y factor (Phase 1
    // fix).
    double bestDist2 = 0.0;
    std::uint32_t bestId = 0;
    bool haveBest = false;
    for (std::uint32_t id : candidates) {
        const auto& rec = glState_->aerodromeStore_.record(id);
        double px = 0.0, py = 0.0;
        camCopy.worldToScreen(rec.latDD, rec.lonDD, px, py);
        const double dx = px - sx;
        const double dy = py - sy;
        const double d2 = dx * dx + dy * dy;
        if (!haveBest || d2 < bestDist2) {
            bestDist2 = d2;
            bestId = id;
            haveBest = true;
        }
    }
    if (!haveBest) return false;
    // Reject anything outside 40 px (catches edge cases where the
    // bbox overshoot landed a record just outside the radius).
    constexpr double kMaxDistPx = 40.0;
    if (bestDist2 > kMaxDistPx * kMaxDistPx) return false;

    const auto& hit = glState_->aerodromeStore_.record(bestId);
    out.hit    = true;
    out.latDD  = hit.latDD;
    out.lonDD  = hit.lonDD;
    out.elevFt = hit.elevFt;
    // Fixed-size NUL-terminated fields. `std::strncpy` with explicit
    // NUL-fill is safer than std::memcpy when the source is not
    // known to be NUL-terminated at the destination capacity. The
    // parser guarantees a NUL at the end of each char[] so the
    // strncpy's natural behaviour is fine.
    std::strncpy(out.icao, hit.icao, sizeof(out.icao) - 1);
    out.icao[sizeof(out.icao) - 1] = '\0';
    std::strncpy(out.name, hit.name, sizeof(out.name) - 1);
    out.name[sizeof(out.name) - 1] = '\0';
    std::strncpy(out.type, hit.type, sizeof(out.type) - 1);
    out.type[sizeof(out.type) - 1] = '\0';
    return true;
#else
    (void)sx; (void)sy;
    return false;
#endif
}

// -----------------------------------------------------------------------
// Phase E — navaids (VOR / DME / NDB) overlay surface
// -----------------------------------------------------------------------

bool Engine::openNavaidsDatabaseFromText(const std::string& text) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Mirror openAerodromesDatabaseFromText: cache the text if
    // glState_ is not ready yet so the next tick() applies it.
    if (glState_ == nullptr) {
        pendingNavaidText_ = text;
        return true;
    }
    if (!glState_->navaidStore_.loadFromText(text)) return false;
    // Wire the renderer against the engine's private store. The
    // renderer does NOT own the store — closeNavaidsDatabase() does
    // the detach + close.
    glState_->navaidRenderer_.attach(&glState_->navaidStore_);
    glState_->visibleNavaids_.store(0);
    return true;
#else
    (void)text;
    return false;
#endif
}

void Engine::closeNavaidsDatabase() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->navaidRenderer_.attach(nullptr);
    glState_->navaidStore_.close();
    glState_->visibleNavaids_.store(0);
#endif
}

NavaidsState Engine::navaidsState() const noexcept {
    NavaidsState out{};
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return out;
    out.visible = glState_->visibleNavaids_.load();
    out.total   = static_cast<std::uint32_t>(glState_->navaidStore_.size());
#endif
    return out;
}

bool Engine::nearestNavaid(double sx, double sy,
                           NearestNavaidResult& out) const noexcept {
    out = NearestNavaidResult{};
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return false;
    if (glState_->navaidStore_.empty()) return false;
    if (glState_->width == 0u || glState_->height == 0u) return false;

    // Same hit-test pattern as nearestAerodrome (see lines above).
    // The 40-px radius is a bit larger than the visible 80-px rose
    // — but a Navaid's compass rose is the primary click target, so
    // 40 px (half the rose's edge) is the right ballpark for a "tap
    // near the centre" gesture. VORs clustered tightly (e.g. JSV
    // and RAV at OR Tambo) are within ~5 km of each other, so the
    // closest-by-screen-distance re-projection picks the one the
    // user actually tapped.
    double tapLat = 0.0, tapLon = 0.0;
    std::vector<std::uint32_t> candidates;
    candidates.reserve(16);
    aviation::geo::Camera camCopy{};
    {
        std::lock_guard<std::mutex> lk(glState_->cameraMutex_);
        glState_->cam_.screenToLatLon(sx, sy, tapLat, tapLon);
        const int zi = static_cast<int>(std::floor(glState_->cam_.zoom + 1e-9));
        if (zi < 0 || zi > 30) return false;
        const double scale = static_cast<double>(1ULL << zi);
        const double pxPerSlippyUnitX = scale * static_cast<double>(glState_->width)  / 4.0;
        const double pxPerSlippyUnitY = scale * static_cast<double>(glState_->height) / 4.0;
        constexpr double kPi = 3.14159265358979323846;
        const double cosLat = std::cos(glState_->cam_.lat * (kPi / 180.0));
        const double safeCosLat = (std::fabs(cosLat) < 1e-6) ? 1e-6 : cosLat;
        constexpr double kRadiusPx = 40.0;
        const double radiusDegLon = kRadiusPx * 360.0 / pxPerSlippyUnitX;
        const double radiusDegLat = kRadiusPx * 360.0 * safeCosLat / pxPerSlippyUnitY;
        if (radiusDegLat > 5.0) return false;
        if (radiusDegLon > 5.0) return false;
        const aviation::geometry::Bounds<double> range{
            tapLat - radiusDegLat, tapLat + radiusDegLat,
            tapLon - radiusDegLon, tapLon + radiusDegLon,
        };
        glState_->navaidStore_.nearestInRadius(range, candidates, 16);
        camCopy = glState_->cam_;
    }
    if (candidates.empty()) return false;

    double bestDist2 = 0.0;
    std::uint32_t bestId = 0;
    bool haveBest = false;
    for (std::uint32_t id : candidates) {
        const auto& rec = glState_->navaidStore_.record(id);
        double px = 0.0, py = 0.0;
        camCopy.worldToScreen(rec.latDD, rec.lonDD, px, py);
        const double dx = px - sx;
        const double dy = py - sy;
        const double d2 = dx * dx + dy * dy;
        if (!haveBest || d2 < bestDist2) {
            bestDist2 = d2;
            bestId = id;
            haveBest = true;
        }
    }
    if (!haveBest) return false;
    constexpr double kMaxDistPx = 40.0;
    if (bestDist2 > kMaxDistPx * kMaxDistPx) return false;

    const auto& hit = glState_->navaidStore_.record(bestId);
    out.hit       = true;
    out.latDD     = hit.latDD;
    out.lonDD     = hit.lonDD;
    out.frequency = hit.frequency;
    std::strncpy(out.ident, hit.ident, sizeof(out.ident) - 1);
    out.ident[sizeof(out.ident) - 1] = '\0';
    std::strncpy(out.name, hit.name, sizeof(out.name) - 1);
    out.name[sizeof(out.name) - 1] = '\0';
    std::strncpy(out.type, hit.type, sizeof(out.type) - 1);
    out.type[sizeof(out.type) - 1] = '\0';
    return true;
#else
    (void)sx; (void)sy;
    return false;
#endif
}

// -----------------------------------------------------------------------
// Phase 2 follow-up — SDF font for aerodrome labels
// -----------------------------------------------------------------------

bool Engine::openSdfAtlasFromBytes(const std::string& bytes) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Mirrors openAerodromesDatabaseFromText: cache the bytes if
    // glState_ is not up yet so the next tick() applies them on the
    // GL thread. We deliberately do NOT touch glState_->sdfAtlas_
    // here even when glState_ is up — the worker thread has no EGL
    // context and the loader's setData() is just a CPU-side copy +
    // flag-set (safe), but the actual glTexImage2D upload has to
    // happen on the GL thread via ensureGlUploaded() inside the
    // renderer's drawLabels(). We can hand the bytes to
    // sdfAtlas_.setData() directly because the bytes are unchanged
    // after the std::string copy lands in the loader's internal
    // vector; no GL state is touched.
    if (glState_ == nullptr) {
        pendingSdfAtlas_ = bytes;
        return true;
    }
    return glState_->sdfAtlas_.setData(
        reinterpret_cast<const std::uint8_t*>(bytes.data()),
        bytes.size());
#else
    (void)bytes;
    return false;
#endif
}

void Engine::closeSdfAtlas() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->sdfAtlas_.release();
#endif
}

bool Engine::openOwnshipIconFromBytes(const std::string& bytes) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Mirror openSdfAtlasFromBytes: cache the raw PNG bytes in
    // pendingOwnshipIcon_ if glState_ is not up yet so the next
    // tick() decodes + uploads on the GL thread. If glState_ is up,
    // we can decode + setData immediately because:
    //   * PngDecoder::decode is a pure CPU operation (libpng
    //     error-handling with setjmp, no GL).
    //   * OwnshipIconAtlas::setData is a memcpy + flag-set (no GL).
    //
    // The actual glTexImage2D happens later, lazily, in
    // OwnshipRenderer::drawFrame() -> ownshipIconAtlas_.ensureGlUploaded().
    if (glState_ == nullptr) {
        pendingOwnshipIcon_ = bytes;
        __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                            "openOwnshipIcon: glState_ null, cached %zu bytes",
                            bytes.size());
        return true;
    }
    std::vector<std::uint8_t> rgba;
    std::uint32_t w = 0;
    std::uint32_t h = 0;
    if (!glState_->decoder_.decode(
            reinterpret_cast<const std::uint8_t*>(bytes.data()),
            bytes.size(), rgba, w, h)) {
        __android_log_print(ANDROID_LOG_WARN, "AviationEngine",
                            "openOwnshipIcon: PNG decode FAILED (%zu bytes)",
                            bytes.size());
        return false;
    }
    const bool ok = glState_->ownshipIconAtlas_.setData(rgba.data(), w, h);
    __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                        "openOwnshipIcon: decoded %u x %u, setData %s",
                        w, h, ok ? "OK" : "FAILED");
    return ok;
#else
    (void)bytes;
    return false;
#endif
}

void Engine::closeOwnshipIcon() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->ownshipIconAtlas_.release();
#endif
    pendingOwnshipIcon_.clear();
}

void Engine::setFlightPlans(
    const std::vector<aviation::geo::FlightPlan>& plans) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ != nullptr) {
        glState_->flightPlanStore_.setPlans(plans);
    }
#else
    (void)plans;
#endif
}

void Engine::setActiveFlightPlan(std::uint32_t id) noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return;
    glState_->flightPlanStore_.setActive(id);
#else
    (void)id;
#endif
}

std::uint32_t Engine::activeFlightPlan() const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (glState_ == nullptr) return 0u;
    return glState_->flightPlanStore_.active();
#else
    return 0u;
#endif
}

} // namespace aviation::core