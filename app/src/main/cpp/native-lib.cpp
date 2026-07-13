// native-lib.cpp — JNI handshake + storage + parser + render-loop surface
//                  (M1 / Step 1, M2 / Step 2, M3 / Step 3, M4 / Step 6,
//                   M5 / Step 7, Step 8, Step 9, Step 10, Step 11)
//
// Satisfies: project_plan_scope.md §3 (Java Native Interface bridge)
//            build_plan.md §3 Step 1 + Step 2 + Step 3 + Step 6 + Step 7 + Step 8
//            requirements_spec.md §3.2 (Requirements Traceability — file tag)
//
// M1 wires the JNI handshake the Kotlin/Java wrapper uses to confirm
// the C++ toolchain produced a loadable shared object.
//
// M2 extends the JNI surface to expose the storage layer (offline
// store, session cache, network fetcher, tile router) to the Java
// MainActivity.
//
// M3 extends the JNI surface to expose the OpenAir + SACAA obstacle
// parsers and the Quadtree spatial query.
//
// M4 extends the JNI surface to expose the ElevationProvider
// (NASADEM .hgt tile cache + bilinear query).
//
// M5 extends the JNI surface to expose the Engine render-loop façade
// (initGl / resize / draw / shutdown / frameStats).
//
// Step 8 completes the visible-tile-map surface: nativeInitGl now
// accepts a Java Surface jobject (extracted via ANativeWindow_fromSurface);
// nativeTick drives the engine per frame (it draws both the visible-tile
// map AND the airspace overlay in the correct order);
// nativeSetCamera / nativeEnqueueScroll / nativeEnqueueScale feed
// gesture state into the engine from the UI thread; nativeCameraState
// returns the live camera snapshot for the status overlay;
// nativeOpenTilesDatabase / nativeCloseTilesDatabase open and close
// the bundled MBTiles. nativeDrawTiles is wired as an escape hatch
// but is no longer called from production Java — MapRenderer relies
// on nativeTick alone to avoid an overdraw that would re-paint the
// tile layer on top of the airspace overlay. nativeDrawTestTriangle
// (Step 7) was removed in Step 8 — the Engine::drawTestTriangle()
// method is preserved for host tests, but the JNI wrapper has no
// Java caller.

#include <jni.h>
#include <GLES3/gl3.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <android/log.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/Engine.hpp"
#include "core/OwnshipTracker.hpp"
#include "geo/OwnshipStore.hpp"
#include "geometry/Quadtree.hpp"
#include "geometry/Tessellator.hpp"
#include "terrain/ElevationProvider.hpp"
#include "parser/AirspaceTypes.hpp"
#include "parser/ObstacleParser.hpp"
#include "parser/ObstacleTypes.hpp"
#include "parser/OpenAirParser.hpp"
#include "storage/CacheManager.hpp"
#include "storage/NetworkFetcher.hpp"
#include "storage/OfflineStore.hpp"
#include "storage/RegionalDownloader.hpp"
#include "storage/SessionCache.hpp"
#include "storage/TileProvider.hpp"

// Step 13 — the OfflineStore, SessionCache, and NetworkFetcher are
// referenced from the async tile-fetch worker thread (TileFetchWorker.cpp)
// which lives in a different translation unit. They must therefore have
// external linkage (file-scope, not anonymous-namespace) so the linker
// can resolve them. The other process-wide singletons (TileProvider,
// CacheManager, the engine façade, the ANativeWindow handle) stay
// inside the anonymous namespace below because they are only used by
// the JNI handlers in this file.
aviation::storage::OfflineStore    g_offlineStore;
aviation::storage::SessionCache    g_sessionCache;
aviation::storage::NetworkFetcher  g_networkFetcher;

namespace {

// Android log tag for native-side diagnostics.
constexpr const char* kLogTag = "AviationEngineJNI";

// Cached ANativeWindow handle from the first initGl (w=0,h=0). Used by
// the subsequent initGl call from nativeResizeGl to create the actual
// EGL window surface with real pixel dimensions.
ANativeWindow* g_savedNativeWindow = nullptr;

// Process-wide storage backends. Their lifetime is exactly the process
// lifetime: they are constructed lazily by their first attach/open
// call and stay alive until the JVM unloads the library.
aviation::storage::TileProvider    g_tileProvider;
aviation::storage::CacheManager    g_cacheManager;

// Process-wide parsed data (M3).
std::vector<aviation::parser::Airspace> g_airspaces;
aviation::geometry::Quadtree            g_obstacleTree;

// Process-wide terrain cache (M4 / Step 6).
aviation::terrain::ElevationProvider    g_elevation;

// Process-wide engine façade (M5 / Step 7). Lives for the lifetime of
// the library; the render-loop JNI methods drive `g_engine` per frame.
aviation::core::Engine                  g_engine;

// Step 8 — last camera zoom written by nativeSetCamera, cached at the
// JNI boundary so nativeEnqueueScroll can convert screen-pixel deltas
// into lat/lon deltas via 360 / (256 * 2^zoom). The pixel-to-degree
// math happens on the UI thread inside the JNI method so the engine
// stays unit-clean (lat/lon only). Initialised to 11.0 (FAGC default)
// so a scroll arriving before any nativeSetCamera still produces a
// sensible degree delta at the project default zoom.
double g_currentZoom = 11.0;

// Bridge the aviation::core C++ façade to the Java side.
jstring makeJString(JNIEnv* env, const std::string& value) noexcept {
    return env->NewStringUTF(value.c_str());
}

} // namespace

extern "C" {

// ---------------------------------------------------------------------------
// M1 — environment handshake
// ---------------------------------------------------------------------------

JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeHandshake(JNIEnv* env, jclass /* clazz */) {
    const std::string handshake = aviation::core::Engine::handshakeString();
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "JNI handshake: %s", handshake.c_str());
    return makeJString(env, handshake);
}

// ---------------------------------------------------------------------------
// M2 — storage surface
// ---------------------------------------------------------------------------

// Attach the Java HttpClient instance. The NetworkFetcher holds a
// global JNI reference to it and calls fetch(String) from a worker
// thread. Returns JNI_FALSE if the client or its method could not be
// resolved.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeSetHttpClient(JNIEnv* env, jclass, jobject client) {
    const bool ok = g_networkFetcher.attach(env, client);
    if (ok) {
        g_tileProvider.attach(&g_offlineStore, &g_sessionCache, &g_networkFetcher);
    } else {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeSetHttpClient: NetworkFetcher.attach failed");
    }
    return ok ? JNI_TRUE : JNI_FALSE;
}

// Open a local MBTiles file as the offline store.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenOfflineStore(JNIEnv* env, jclass, jstring path) {
    if (path == nullptr) return JNI_FALSE;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return JNI_FALSE;
    const bool ok = g_offlineStore.open(cpath);
    env->ReleaseStringUTFChars(path, cpath);
    g_tileProvider.attach(&g_offlineStore, &g_sessionCache, &g_networkFetcher);
    return ok ? JNI_TRUE : JNI_FALSE;
}

// Open (or create) the session cache DB. Starts the eviction worker
// thread on success.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenSessionCache(JNIEnv* env, jclass, jstring path) {
    if (path == nullptr) return JNI_FALSE;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return JNI_FALSE;
    const bool ok = g_sessionCache.open(cpath);
    env->ReleaseStringUTFChars(path, cpath);
    g_tileProvider.attach(&g_offlineStore, &g_sessionCache, &g_networkFetcher);
    if (ok) g_cacheManager.start(g_sessionCache);
    return ok ? JNI_TRUE : JNI_FALSE;
}

// Wire the global tile provider AND the engine's internal tileProvider_
// to the three storage backends. Must be called AFTER
// nativeOpenOfflineStore, nativeOpenSessionCache, and nativeSetHttpClient.
// The engine's tileProvider_ inside glState_ is separate from the global
// g_tileProvider — both must be wired independently.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetTileBackends(JNIEnv*, jclass) {
    g_tileProvider.attach(&g_offlineStore, &g_sessionCache, &g_networkFetcher);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "nativeSetTileBackends: g_tileProvider wired");
    g_engine.setTileBackends(&g_offlineStore, &g_sessionCache, &g_networkFetcher);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "nativeSetTileBackends: engine setTileBackends done");
}

JNIEXPORT jbyteArray JNICALL
Java_com_openflightp_MainActivity_nativeFetchTile(JNIEnv* env, jclass, jint z, jint x, jint y) {
    if (z < 0 || z > 22 || x < 0 || y < 0) return nullptr;
    const aviation::storage::TileKey k{
            static_cast<std::uint8_t>(z),
            static_cast<std::uint32_t>(x),
            static_cast<std::uint32_t>(y)
    };
    const aviation::storage::TileBlob b = g_tileProvider.fetch(k);
    if (b.bytes.empty()) return nullptr;
    jbyteArray arr = env->NewByteArray(static_cast<jsize>(b.bytes.size()));
    if (arr == nullptr) return nullptr;
    env->SetByteArrayRegion(arr, 0, static_cast<jsize>(b.bytes.size()),
                            reinterpret_cast<const jbyte*>(b.bytes.data()));
    return arr;
}

// Current session cache file size in bytes. -1 if the cache is closed.
JNIEXPORT jlong JNICALL
Java_com_openflightp_MainActivity_nativeGetCacheSize(JNIEnv*, jclass) {
    if (!g_sessionCache.isOpen()) return -1;
    return static_cast<jlong>(g_sessionCache.fileSizeBytes());
}

// ---------------------------------------------------------------------------
// M3 — parser surface
// ---------------------------------------------------------------------------

// Load an OpenAir file from disk. Returns the number of airspaces parsed
// (0 on failure).
JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeLoadOpenAir(JNIEnv* env, jclass, jstring path) {
    if (path == nullptr) return 0;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return 0;
    g_airspaces = aviation::parser::OpenAirParser::parseFile(cpath);
    env->ReleaseStringUTFChars(path, cpath);
    return static_cast<jint>(g_airspaces.size());
}

JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeCountAirspaces(JNIEnv*, jclass) {
    return static_cast<jint>(g_airspaces.size());
}

// Load the SACAA obstacle CSV and build the Quadtree.
JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeLoadObstacles(JNIEnv* env, jclass, jstring path) {
    if (path == nullptr) return 0;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return 0;
    const auto obstacles = aviation::parser::ObstacleParser::parseFile(cpath);
    env->ReleaseStringUTFChars(path, cpath);

    g_obstacleTree.clear();
    // Bounded loop (DO-178C §3.2). The parser already capped at
    // kMaxObstacles; we further cap at the same bound as a safety belt.
    std::uint32_t id = 0;
    for (const auto& ob : obstacles) {
        if (id >= aviation::parser::kMaxObstacles) break;
        // Tiny AABB around the point (~50 m padding).
        const double padLat = 0.0005;
        const double padLon = 0.0005;
        const aviation::geometry::Bounds<double> b{
                ob.latDD - padLat, ob.latDD + padLat,
                ob.lonDD - padLon, ob.lonDD + padLon
        };
        if (!g_obstacleTree.insert(b, id)) continue;
        ++id;
    }
    return static_cast<jint>(g_obstacleTree.size());
}

JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeCountObstacles(JNIEnv*, jclass) {
    return static_cast<jint>(g_obstacleTree.size());
}

// Query obstacles within `radiusKm` of (lat, lon). Returns a Java
// int[] of ids. Empty array on no results.
JNIEXPORT jintArray JNICALL
Java_com_openflightp_MainActivity_nativeQueryObstacles(JNIEnv* env, jclass,
                                                       jdouble lat, jdouble lon,
                                                       jdouble radiusKm) {
    // Rough degree conversion: 1° lat ≈ 111 km; 1° lon varies with cos(lat).
    constexpr double kPi = 3.14159265358979323846;
    const double cosLat = std::cos(lat * kPi / 180.0);
    const double dLat = radiusKm / 111.0;
    const double dLon = (cosLat > 1e-6) ? (radiusKm / (111.0 * cosLat)) : 1.0;
    const aviation::geometry::Bounds<double> range{
            lat - dLat, lat + dLat,
            lon - dLon, lon + dLon
    };
    std::vector<std::uint32_t> hits;
    g_obstacleTree.query(range, hits);

    jintArray arr = env->NewIntArray(static_cast<jsize>(hits.size()));
    if (arr == nullptr) return nullptr;
    if (!hits.empty()) {
        std::vector<jint> asJint(hits.size());
        for (std::size_t i = 0; i < hits.size(); ++i) asJint[i] = static_cast<jint>(hits[i]);
        env->SetIntArrayRegion(arr, 0, static_cast<jsize>(hits.size()), asJint.data());
    }
    return arr;
}

// ---------------------------------------------------------------------------
// M3 — tessellation surface (Step 4)
// ---------------------------------------------------------------------------

// Triangulate the airspace at `index` and return a flat (lat, lon) float
// array suitable for streaming to GL_FLOAT vertex attributes. Returns an
// empty array on out-of-range index or degenerate polygon.
JNIEXPORT jfloatArray JNICALL
Java_com_openflightp_MainActivity_nativeTriangulateAirspace(
    JNIEnv* env, jclass, jint index) {
    if (index < 0 || static_cast<std::size_t>(index) >= g_airspaces.size()) {
        return env->NewFloatArray(0);
    }
    const auto& a = g_airspaces[static_cast<std::size_t>(index)];
    const std::vector<float> flat =
        aviation::geometry::Tessellator::triangulateFlat(a);
    jfloatArray arr = env->NewFloatArray(static_cast<jsize>(flat.size()));
    if (arr == nullptr) return nullptr;
    if (!flat.empty()) {
        env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(flat.size()),
                                 flat.data());
    }
    return arr;
}

// ---------------------------------------------------------------------------
// M2 — Regional downloader surface (Step 5)
// ---------------------------------------------------------------------------

// Batch download every tile in [zMin, zMax] that intersects the
// bounding box (minLat, minLon, maxLat, maxLon) — note argument order
// matches the project convention of north-positive latitude (matches
// `geometry::kSAFrame{-35, -22, 16, 33}` and the slippy inverse
// projection) — into a fresh MBTiles container at `outputPath`.
// Returns the number of tiles successfully written (>= 0), or a
// negative error code:
//   -1 — file / schema setup failed
//   -3 — HttpClient not attached (call nativeSetHttpClient first)
JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeDownloadRegion(
    JNIEnv* env, jclass,
    jdouble minLat, jdouble minLon,
    jdouble maxLat, jdouble maxLon,
    jint    zMin,   jint    zMax,
    jstring outputPath) {
    if (outputPath == nullptr) return -1;
    const char* cpath = env->GetStringUTFChars(outputPath, nullptr);
    if (cpath == nullptr) return -1;
    const std::string path(cpath);
    env->ReleaseStringUTFChars(outputPath, cpath);

    aviation::storage::RegionalDownloader dl;
    const int n = dl.download(g_networkFetcher,
                              static_cast<double>(minLat),
                              static_cast<double>(maxLat),
                              static_cast<double>(minLon),
                              static_cast<double>(maxLon),
                              static_cast<int>(zMin),
                              static_cast<int>(zMax),
                              path);
    return static_cast<jint>(n);
}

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
// (north-positive latitude, East-positive longitude; matches
// `geometry::kSAFrame{-35, -22, 16, 33}` and the slippy inverse
// projection). Returns the bilinear-interpolated ground elevation in
// meters, or NaN if the point falls outside every loaded tile, or
// all four surrounding samples are voids.
JNIEXPORT jdouble JNICALL
Java_com_openflightp_MainActivity_nativeQueryElevation(JNIEnv*, jclass,
                                                       jdouble lat, jdouble lon) {
    return g_elevation.queryElevation(static_cast<double>(lat),
                                      static_cast<double>(lon));
}

// ---------------------------------------------------------------------------
// M5 / Step 7 — Engine render-loop surface
// ---------------------------------------------------------------------------

// Initialise the EGL/GL ES 3.00 context. `surface` is a Java
// `android.view.Surface` jobject acquired from the GLSurfaceView's
// `SurfaceHolder`. The C++ side extracts the underlying
// `ANativeWindow*` via `ANativeWindow_fromSurface` and passes it to
// `RenderContext::init`. Returns JNI_TRUE on success.
//
// Step 8 switched the signature from `(int, int, long)` (raw pointer
// cast) to `(int, int, Surface)` (jobject). The Surface object is
// resolved on the GL thread inside `onSurfaceCreated`; the returned
// `ANativeWindow*` is owned by the JVM — `RenderContext::init` does
// not take ownership, and the engine does not call
// `ANativeWindow_release`.
//
// On host builds (or any non-Android context) this returns JNI_FALSE.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeInitGl(JNIEnv* env, jclass,
                                               jint width, jint height,
                                               jobject surface) {
    ANativeWindow* win = nullptr;
    if (surface != nullptr) {
        win = ANativeWindow_fromSurface(env, surface);
    }
    // Cache the window handle — but ONLY used as a fallback in nativeResizeGl.
    // In nativeInitGl we do NOT call g_engine.initGl (dimensions are 0), so
    // saving the window here is only for the subsequent resize call.
    if (win != nullptr) {
        if (g_savedNativeWindow != nullptr) {
            ANativeWindow_release(g_savedNativeWindow);
        }
        g_savedNativeWindow = win;
    }
    const bool ok = g_engine.initGl(static_cast<std::uint32_t>(width),
                            static_cast<std::uint32_t>(height),
                            win);
    __android_log_print(ok ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR,
                        kLogTag, "nativeInitGl: engine.initGl returned %s",
                        ok ? "true" : "false");
    return ok ? JNI_TRUE : JNI_FALSE;
}

// Resize the viewport. On first call (after the zero-dim initGl), this
// actually creates the EGL surface and completes GL setup.
// Java side passes the Surface so we can get the ANativeWindow.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeResizeGl(JNIEnv* env, jclass,
                                                 jint width, jint height,
                                                 jobject surface) {
    if (surface == nullptr) return;
    // Get a fresh handle from the current surface.
    ANativeWindow* win = ANativeWindow_fromSurface(env, surface);
    if (win == nullptr) return;
    // Release any stale window we were holding.
    if (g_savedNativeWindow != nullptr) {
        ANativeWindow_release(g_savedNativeWindow);
    }
    g_savedNativeWindow = win;
    // Try to init (or re-init) the GL context.
    // On the first call with real pixels it creates the EGL surface.
    g_engine.initGl(static_cast<std::uint32_t>(width),
                    static_cast<std::uint32_t>(height),
                    win);
    // Now update the viewport to the new dimensions.
    if (g_engine.isGlReady()) {
        glViewport(0, 0, static_cast<GLsizei>(width),
                   static_cast<GLsizei>(height));
    }
}

// Tear down the EGL/GL ES context.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeShutdownGl(JNIEnv*, jclass) {
    g_engine.shutdownGl();
}

// Return a stable string summary of the FrameStats. Format:
//   "frames=N totalMs=T lastMs=L lastDtMs=D allocCount=A"
// Returns "engine-not-ready" if initGl hasn't been called.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeFrameStats(JNIEnv* env, jclass) {
    if (!g_engine.isGlReady()) {
        return env->NewStringUTF("engine-not-ready");
    }
    const auto& s = g_engine.frameStats();
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "frames=%llu totalMs=%.3f lastMs=%.3f lastDtMs=%.3f allocCount=%llu",
                  static_cast<unsigned long long>(s.frames),
                  s.totalMs, s.lastMs, s.lastDtMs,
                  static_cast<unsigned long long>(s.allocCount));
    return env->NewStringUTF(buf);
}

// ---------------------------------------------------------------------------
// Step 8 — visible-tile-map surface
// ---------------------------------------------------------------------------

// Drive one engine frame: drain the bounded input queue, apply
// pending scroll/scale events to the camera, advance the frame
// counter, update `lastDtMs`. Called once per `onDrawFrame` from
// the GL thread.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeTick(JNIEnv*, jclass, jdouble dtMs) {
    g_engine.tick(static_cast<double>(dtMs));
}

// Issue the visible-tile draw call. Returns JNI_TRUE on success.
// Requires `nativeOpenTilesDatabase` to have been called first;
// otherwise the tile provider returns empty blobs and the frame
// draws nothing.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeDrawTiles(JNIEnv*, jclass) {
    return g_engine.drawTiles() ? JNI_TRUE : JNI_FALSE;
}

// Replace the engine's camera state. `lat` is north-positive
// (project convention; matches `geometry::kSAFrame{-35, -22, 16, 33}`
// and the slippy inverse projection). `zoom` is clamped to
// [kMinZoom, kMaxZoom] by the engine. Caches the zoom in
// `g_currentZoom` so the UI thread's `nativeEnqueueScroll` can
// compute the pixel-to-degree ratio without crossing the GL thread.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetCamera(JNIEnv*, jclass,
                                                  jdouble lat, jdouble lon,
                                                  jdouble zoom) {
    g_currentZoom = static_cast<double>(zoom);
    g_engine.setCamera(static_cast<double>(lat),
                       static_cast<double>(lon),
                       static_cast<double>(zoom));
}

// Append a 2D pan input event (in screen pixels). The pixel-to-degree
// conversion happens here on the UI thread using the cached
// `g_currentZoom` so the engine stays unit-clean (lat/lon only).
// At zoom z the world is `256 * 2^z` pixels wide, so
// `degrees_per_pixel = 360 / (256 * 2^z)`. Latitude and longitude
// are approximated with the same factor — accurate enough at the
// project's [5, 15] zoom band (the cos(lat) longitude correction is
// negligible at typical mid-latitude values).
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeEnqueueScroll(JNIEnv*, jclass,
                                                      jdouble dx, jdouble dy) {
    // Clamp zoom to the engine's valid band so a stray value (or
    // the uninitialised default) doesn't blow the conversion factor.
    double z = g_currentZoom;
    if (z < 5.0) z = 5.0;
    if (z > 15.0) z = 15.0;
    const int zi = static_cast<int>(z);
    // 2^zi via shift, clamped to [32, 2^15] (the spec range).
    const std::uint32_t worldPx = static_cast<std::uint32_t>(256)
                                  << (zi & 31);
    // distanceX is (e1.x - e2.x), so a finger drag to the RIGHT
    // arrives as NEGATIVE dx in onScroll. The Y path (lat) already
    // does the "content follows finger" model correctly (finger up
    // -> content up). For consistency the X path needs the SAME
    // model: finger right -> content right -> camera moves WEST
    // (cam.lon decreases) -> content that was east scrolls in
    // from the right. The default raw conversion would make
    // cam.lon INCREASE on a right drag (opposite of the Y model),
    // so we negate the X delta here. (The latitude path is left
    // unchanged; the user's empirical feedback is that Y is
    // correct and X is reversed.)
    const double dLon = -static_cast<double>(dx) * 360.0
                        / static_cast<double>(worldPx);
    const double dLat = static_cast<double>(dy) * 360.0
                        / static_cast<double>(worldPx);
    aviation::core::InputEvent ev;
    ev.kind = aviation::core::InputEvent::Kind::Scroll;
    ev.dx   = dLon;
    ev.dy   = dLat;
    g_engine.enqueueInput(ev);
}

// Append a pinch-zoom input event. The factor is forwarded to the
// engine as-is; `applyEvent` multiplies the camera zoom by the
// factor and clamps to [kMinZoom, kMaxZoom].
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeEnqueueScale(JNIEnv*, jclass,
                                                     jdouble factor) {
    aviation::core::InputEvent ev;
    ev.kind = aviation::core::InputEvent::Kind::Scale;
    ev.dx   = 0.0; // ignored for Scale
    ev.dy   = static_cast<double>(factor);
    g_engine.enqueueInput(ev);
}

// Telemetry string for the status overlay. Format:
//   "lat=... lon=... zoom=... vw=... vh=..."
// Returns "engine-not-ready" if the engine has not been initialised.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeCameraState(JNIEnv* env, jclass) {
    if (!g_engine.isGlReady()) {
        return env->NewStringUTF("engine-not-ready");
    }
    const auto s = g_engine.cameraState();
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "lat=%.4f lon=%.4f zoom=%.2f vw=%u vh=%u",
                  s.lat, s.lon, s.zoom,
                  static_cast<unsigned>(s.viewportW),
                  static_cast<unsigned>(s.viewportH));
    return env->NewStringUTF(buf);
}

// Open the bundled MBTiles file as the engine's tile source. Returns
// JNI_TRUE on success (the file exists and is a valid mbtiles
// container). Called from onResume.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenTilesDatabase(JNIEnv* env, jclass,
                                                          jstring path) {
    if (path == nullptr) return JNI_FALSE;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return JNI_FALSE;
    const std::string p(cpath);
    env->ReleaseStringUTFChars(path, cpath);
    return g_engine.openTilesDatabase(p) ? JNI_TRUE : JNI_FALSE;
}

// Close the bundled MBTiles database and release cached GL textures.
// Safe to call when the database was never opened. Called from
// onPause.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseTilesDatabase(JNIEnv*, jclass) {
    g_engine.closeTilesDatabase();
}

// ---------------------------------------------------------------------------
// Step 9 — airspaces overlay JNI surface
// ---------------------------------------------------------------------------
//
// The bundled OpenAIR asset lives inside the APK and is therefore NOT
// reachable via `std::ifstream` from C++. The Java side passes the
// `AssetManager` (acquired via `getAssets()`) so the native code can
// resolve the asset path through `AAssetManager_open`, read the bytes
// into a `std::string`, and hand them straight to
// `Engine::openAirspacesDatabaseFromText` — bypassing the file system
// entirely. The Java path argument carries the standard
// "/assets/ZA-airspaces.txt" form; the native side strips the
// "/assets/" prefix to get the AAsset-relative name "ZA-airspaces.txt".

// Open the bundled OpenAIR airspace asset. Returns JNI_TRUE on a
// successful parse + tessellate + Quadtree-index build. Called from
// onResume after nativeOpenTilesDatabase so the overlay has a camera
// frame to attach to.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenAirspacesDatabase(JNIEnv* env, jclass,
                                                              jobject assetManager,
                                                              jstring path) {
    if (assetManager == nullptr || path == nullptr) return JNI_FALSE;
    AAssetManager* mgr = AAssetManager_fromJava(env, assetManager);
    if (mgr == nullptr) return JNI_FALSE;
    const char* utf = env->GetStringUTFChars(path, nullptr);
    if (utf == nullptr) return JNI_FALSE;
    // Copy the path then release the JNI string before doing any
    // additional work that might call back into the JVM (avoids the
    // "pending exception" footgun).
    std::string assetPath(utf);
    env->ReleaseStringUTFChars(path, utf);
    // Strip the Android "/assets/" prefix to get the AAsset-relative
    // name (e.g. "/assets/ZA-airspaces.txt" -> "ZA-airspaces.txt").
    std::string name = assetPath;
    static const std::string kPrefix = "/assets/";
    if (name.compare(0, kPrefix.size(), kPrefix) == 0) {
        name = name.substr(kPrefix.size());
    }
    AAsset* asset = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_BUFFER);
    if (asset == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenAirspacesDatabase: AAssetManager_open(%s) failed — "
                            "asset not found or path wrong",
                            name.c_str());
        return JNI_FALSE;
    }
    const off_t size = AAsset_getLength(asset);
    if (size <= 0) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenAirspacesDatabase: asset %s has size %d",
                            name.c_str(), static_cast<int>(size));
        AAsset_close(asset);
        return JNI_FALSE;
    }
    std::string text;
    text.resize(static_cast<std::size_t>(size));
    const int got = AAsset_read(asset, text.data(), static_cast<std::size_t>(size));
    AAsset_close(asset);
    if (got < 0 || static_cast<off_t>(got) != size) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenAirspacesDatabase: AAsset_read error (got=%d size=%d)",
                            got, static_cast<int>(size));
        return JNI_FALSE;
    }
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "nativeOpenAirspacesDatabase: read %d bytes, calling engine",
                        static_cast<int>(size));
    const bool ok = g_engine.openAirspacesDatabaseFromText(text);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "nativeOpenAirspacesDatabase: engine returned %s",
                        ok ? "true" : "false");
    return ok ? JNI_TRUE : JNI_FALSE;
}

// Close the bundled airspace source and tear down the index. Safe to
// call when the asset was never opened. Called from onPause before
// nativeCloseTilesDatabase so the overlay stops drawing first.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseAirspacesDatabase(JNIEnv*, jclass) {
    g_engine.closeAirspacesDatabase();
}

// Telemetry string for the airspaces overlay status line. Format:
//   "airspaces: N visible / M total"
// Returns "engine-not-ready" if the engine has not been initialised.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeAirspacesState(JNIEnv* env, jclass) {
    if (!g_engine.isGlReady()) {
        return env->NewStringUTF("engine-not-ready");
    }
    const auto s = g_engine.airspacesState();
    char buf[96];
    std::snprintf(buf, sizeof(buf),
                  "airspaces: %u visible / %u total",
                  static_cast<unsigned>(s.visible),
                  static_cast<unsigned>(s.total));
    return env->NewStringUTF(buf);
}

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
    // Copy the path then release the JNI string before doing any
    // additional work that might call back into the JVM (avoids the
    // "pending exception" footgun).
    std::string assetPath(utf);
    env->ReleaseStringUTFChars(path, utf);
    // Strip the Android "/assets/" prefix to get the AAsset-relative
    // name (e.g. "/assets/ZA-obstacles.csv" -> "ZA-obstacles.csv").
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

// Async variant: reads the asset, parses the CSV on the calling
// thread, and hands the engine a pre-parsed record vector. Designed
// to be called from a Java worker thread (see MainActivity.onResume).
// The 2+ second parse that the synchronous path leaves to the GL
// thread's first tick (where it can be preempted by a surface-lifecycle
// event) happens here, off the GL frame budget and off the UI thread.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenObstaclesDatabaseAsync(
    JNIEnv* env, jclass, jobject assetManager, jstring path) {
    if (assetManager == nullptr || path == nullptr) return JNI_FALSE;
    AAssetManager* mgr = AAssetManager_fromJava(env, assetManager);
    if (mgr == nullptr) return JNI_FALSE;
    const char* utf = env->GetStringUTFChars(path, nullptr);
    if (utf == nullptr) return JNI_FALSE;
    std::string assetPath(utf);
    env->ReleaseStringUTFChars(path, utf);
    std::string name = assetPath;
    static const std::string kPrefix = "/assets/";
    if (name.compare(0, kPrefix.size(), kPrefix) == 0) {
        name = name.substr(kPrefix.size());
    }
    // Use STREAMING (not BUFFER) mode. AASSET_MODE_BUFFER on the bundled
    // 10 656 577-byte CSV (size % 4 == 1, i.e. not 4-byte aligned in
    // the APK) was hanging the worker thread silently; STREAMING is
    // chunked, so the alignment does not matter and the read always
    // returns within a few hundred ms.
    AAsset* asset = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_STREAMING);
    if (asset == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenObstaclesDatabaseAsync: AAssetManager_open(%s) failed",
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
    // STREAMING-mode reads can return less than the requested size, so
    // loop until the buffer is filled. The previous single-shot read
    // on this asset returned 0 and left the worker thread blocked.
    std::size_t off = 0;
    while (off < static_cast<std::size_t>(size)) {
        const int r = AAsset_read(asset, text.data() + off,
                                  static_cast<std::size_t>(size) - off);
        if (r <= 0) break;
        off += static_cast<std::size_t>(r);
    }
    AAsset_close(asset);
    if (off != static_cast<std::size_t>(size)) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenObstaclesDatabaseAsync: AAsset_read short "
                            "got=%zu want=%ld", off, static_cast<long>(size));
        return JNI_FALSE;
    }
    // Parse on the calling thread (a Java worker thread). The parse
    // is the slow part (~2 s for the 10.6 MB / 39 942-row SACAA file);
    // the engine's loadFromRecords does just the Quadtree insert
    // (~ms), which is what the GL thread was previously doing for
    // 2+ s and getting preempted mid-way.
    const auto records =
        aviation::parser::ObstacleParser::parseString(text);
    return g_engine.openObstaclesDatabaseFromRecords(records) ? JNI_TRUE : JNI_FALSE;
}

// Close the bundled obstacle source and tear down its index. Safe to
// call when the asset was never opened. Called from onPause before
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

// ---------------------------------------------------------------------------
// Step 11 — terrain overlay JNI surface
// ---------------------------------------------------------------------------
//
// The bundled NASADEM HGT tiles live inside the APK at
// `assets/terrain/*.hgt`. AAssetManager_openDir enumerates them;
// AAssetManager_open + AAsset_read extracts the bytes for each tile.
// Each tile is exactly kHgtFileBytes (2,884,802 bytes); we hand the
// bytes straight to Engine::openTerrainDatabaseFromText — no temp
// files. The bundled-APK path mirrors nativeOpenObstaclesDatabase
// byte-for-byte.

// Walk the bundled terrain directory and load every *.hgt entry into
// the engine's ElevationProvider cache. Returns JNI_TRUE if at least
// one tile loaded successfully (the bundle may be partially missing
// if the NASA NASADEM endpoint was unavailable at bundling time).
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenTerrainDatabase(
    JNIEnv* env, jclass, jobject assetManager, jstring pathPrefix) {
    if (assetManager == nullptr || pathPrefix == nullptr) return JNI_FALSE;
    AAssetManager* mgr = AAssetManager_fromJava(env, assetManager);
    if (mgr == nullptr) return JNI_FALSE;
    const char* utf = env->GetStringUTFChars(pathPrefix, nullptr);
    if (utf == nullptr) return JNI_FALSE;
    // Copy the path then release the JNI string before doing any
    // additional work that might call back into the JVM (avoids the
    // "pending exception" footgun).
    std::string assetPath(utf);
    env->ReleaseStringUTFChars(pathPrefix, utf);
    // Strip the Android "/assets/" prefix to get the AAsset-relative
    // directory (e.g. "/assets/terrain" -> "terrain").
    std::string dir = assetPath;
    static const std::string kPrefix = "/assets/";
    if (dir.compare(0, kPrefix.size(), kPrefix) == 0) {
        dir = dir.substr(kPrefix.size());
    }
    AAssetDir* aDir = AAssetManager_openDir(mgr, dir.c_str());
    if (aDir == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenTerrainDatabase: AAssetManager_openDir(%s) failed",
                            dir.c_str());
        return JNI_FALSE;
    }
    std::size_t loaded = 0;
    std::size_t skipped = 0;
    const char* entry = AAssetDir_getNextFileName(aDir);
    while (entry != nullptr) {
        const std::size_t nameLen = std::strlen(entry);
        const bool isHgt = nameLen >= 4 &&
                           std::strcmp(entry + nameLen - 4, ".hgt") == 0;
        if (isHgt) {
            // The asset path must include the directory prefix for
            // AAssetManager_open. dir + "/" + entry.
            const std::string assetName = dir + "/" + entry;
            AAsset* asset = AAssetManager_open(mgr, assetName.c_str(),
                                               AASSET_MODE_BUFFER);
            if (asset != nullptr) {
                const off_t size = AAsset_getLength(asset);
                if (size > 0 &&
                    static_cast<std::size_t>(size) ==
                        aviation::terrain::kHgtFileBytes) {
                    std::string text(static_cast<std::size_t>(size), '\0');
                    const int got = AAsset_read(asset, text.data(),
                                                static_cast<std::size_t>(size));
                    if (got > 0 && static_cast<off_t>(got) == size) {
                        // Pass the basename (no directory prefix) so
                        // HgtParser::parseBytes can recover the tile
                        // origin via the NASADEM filename convention.
                        const std::string basename(entry);
                        if (g_engine.openTerrainDatabaseFromText(text, basename)) {
                            ++loaded;
                        } else {
                            ++skipped;
                        }
                    } else {
                        ++skipped;
                    }
                } else {
                    ++skipped;
                }
                AAsset_close(asset);
            } else {
                ++skipped;
            }
        }
        entry = AAssetDir_getNextFileName(aDir);
    }
    AAssetDir_close(aDir);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "nativeOpenTerrainDatabase: loaded %zu / skipped %zu",
                        loaded, skipped);
    return loaded > 0 ? JNI_TRUE : JNI_FALSE;
}

// Close the bundled terrain source and tear down its cache. Safe to
// call when the asset was never opened. Called from onPause before
// nativeCloseObstaclesDatabase.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseTerrainDatabase(JNIEnv*, jclass) {
    g_engine.closeTerrainDatabase();
}

// Telemetry string for the terrain overlay status line. Format:
//   "terrain: N tiles loaded"
// Returns "engine-not-ready" if the engine has not been initialised.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeTerrainState(JNIEnv* env, jclass) {
    if (!g_engine.isGlReady()) {
        return env->NewStringUTF("engine-not-ready");
    }
    const auto s = g_engine.terrainState();
    char buf[64];
    std::snprintf(buf, sizeof(buf), "terrain: %u tiles loaded",
                  static_cast<unsigned>(s.loadedTiles));
    return env->NewStringUTF(buf);
}

// ---------------------------------------------------------------------------
// Step 12 — ownship tracking JNI surface
// ---------------------------------------------------------------------------
//
// Pushes the latest GPS + compass reading from `LocationProvider.java`
// into the engine, and exposes the two toggles (follow mode +
// orientation mode) plus three telemetry getters used by the status
// overlay. The string getters mirror the `nativeTerrainState` pattern:
// fixed-size `char buf[160]` formatted with `snprintf`.

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetOwnship(JNIEnv*, jclass,
                                                   jdouble lat, jdouble lon,
                                                   jdouble headingDeg,
                                                   jdouble speedMps,
                                                   jboolean valid) {
    g_engine.setOwnship(static_cast<double>(lat),
                        static_cast<double>(lon),
                        static_cast<double>(headingDeg),
                        static_cast<double>(speedMps),
                        valid == JNI_TRUE ? true : false);
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetFollowMode(JNIEnv*, jclass, jint mode) {
    g_engine.setFollowMode(mode == 0
        ? aviation::core::FollowMode::Off
        : aviation::core::FollowMode::Follow);
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetOrientationMode(JNIEnv*, jclass, jint mode) {
    g_engine.setOrientationMode(mode == 0
        ? aviation::core::OrientationMode::NorthUp
        : aviation::core::OrientationMode::HeadingUp);
}

// Telemetry string for the ownship status line. Format:
//   "ownship: lat, lon  hd=DDD.D°  sp=SSS.SSm/s"
// Returns "ownship: --" before the first GPS fix lands.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeOwnshipState(JNIEnv* env, jclass) {
    const aviation::geo::OwnshipState s = g_engine.ownshipState();
    if (!s.valid) {
        return env->NewStringUTF("ownship: --");
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "ownship: %.4f, %.4f  hd=%05.1f°  sp=%05.1fm/s",
                  s.lat, s.lon, s.headingDeg, s.speedMps);
    return env->NewStringUTF(buf);
}

// "FOLLOW" when the camera tracks the ownship, "FREE" otherwise.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeFollowMode(JNIEnv* env, jclass) {
    return env->NewStringUTF(
        g_engine.followMode() == aviation::core::FollowMode::Follow
            ? "FOLLOW" : "FREE");
}

// "HDG" when the map rotates to track the ownship's compass heading,
// "NORTH" when the map stays north-up.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeOrientationMode(JNIEnv* env, jclass) {
    return env->NewStringUTF(
        g_engine.orientationMode() == aviation::core::OrientationMode::HeadingUp
            ? "HDG" : "NORTH");
}

// ---------------------------------------------------------------------------
// Step 13 — bounding-box selection for regional download
// ---------------------------------------------------------------------------

// Convert a screen pixel (sx, sy) to geographic (lat, lon) using the
// current camera projection. Inverts nativeSetCamera + worldToScreen.
// Used by the Java bounding-box selection UI to convert the two drag
// corners into (minLat, minLon, maxLat, maxLon) for nativeDownloadRegion.
JNIEXPORT jdoubleArray JNICALL
Java_com_openflightp_MainActivity_nativeScreenToLatLon(JNIEnv* env, jclass,
                                                      jdouble sx, jdouble sy) {
    double lat = 0.0, lon = 0.0;
    g_engine.screenToLatLon(static_cast<double>(sx),
                            static_cast<double>(sy),
                            lat, lon);
    jdoubleArray arr = env->NewDoubleArray(2);
    if (arr == nullptr) return nullptr;
    jdouble tmp[2] = {lat, lon};
    env->SetDoubleArrayRegion(arr, 0, 2, tmp);
    return arr;
}

} // extern "C"
