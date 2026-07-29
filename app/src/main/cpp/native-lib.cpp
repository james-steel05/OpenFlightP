// native-lib.cpp — JNI handshake + storage + parser + render-loop surface
//                  (M1 / Step 1, M2 / Step 2, M3 / Step 3, M4 / Step 6,
//                   M5 / Step 7, Step 8, Step 9, Step 10, Step 11,
//                   Step 12, Phase 2)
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
#include "geo/FlightPlan.hpp"
#include "geometry/Quadtree.hpp"
#include "geometry/Tessellator.hpp"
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

// Process-wide engine façade (M5 / Step 7). Lives for the lifetime of
// the library; the render-loop JNI methods drive `g_engine` per frame.
aviation::core::Engine                  g_engine;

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
// [kMinZoom, kMaxZoom] by the engine.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetCamera(JNIEnv*, jclass,
                                                  jdouble lat, jdouble lon,
                                                  jdouble zoom) {
    g_engine.setCamera(static_cast<double>(lat),
                       static_cast<double>(lon),
                       static_cast<double>(zoom));
}

// Append a 2D pan input event (in screen pixels). The pixel-to-degree
// conversion happens on the engine side in Camera::applyPixelScroll
// using the live camera state (lat / lon / zoom / width), so the
// JNI layer is unit-agnostic and the conversion can use the
// Mercator cos(lat) factor for vertical pans.
//
// Sign convention: distanceX is (e1.x - e2.x) in Android's onScroll,
// so a finger drag to the RIGHT arrives as NEGATIVE dx. applyPixelScroll
// flips the X sign internally so the "content follows finger" model
// (right drag -> camera moves WEST) is preserved.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeEnqueueScroll(JNIEnv*, jclass,
                                                      jdouble dx, jdouble dy) {
    aviation::core::InputEvent ev;
    ev.kind = aviation::core::InputEvent::Kind::Scroll;
    ev.dx   = static_cast<double>(dx);
    ev.dy   = static_cast<double>(dy);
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
// Map Data / About side-drawer surface
// ---------------------------------------------------------------------------
//
// Returns a multi-line provenance summary the Map Data panel renders.
// Each line is one of:
//   "airspaces|<text>"   — line shown under the OpenFlightMaps section
//   "obstacles|<text>"   — line shown under the SACAA section
//   "<key>|<text>"       — extensible for future categories
//
// Values are baked at build time so the panel can show them without
// needing to parse the asset files at runtime:
//   - airspaces: hard-coded snapshot identifier copied from the
//     OFMX export's own header (the file ships with the OFMX
//     "originator" / "created" stamps and we mirror them here so
//     users can see exactly which snapshot the bundled airspace
//     data came from).
//   - obstacles: __DATE__ — the date this native library was
//     compiled, which is the most defensible proxy for "the date
//     the bundled SACAA obstacle CSV was packaged into this APK".
//     The CSV has no SourceDate column that survives parse, so
//     build-time stamping is the best signal we have.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeDataSources(JNIEnv* env, jclass) {
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "airspaces|OpenFlightMaps OFMX snapshot: "
                  "ofmx editor v1.0.62 (build 338), exported 14/06/2026 07:50:34 UTC\n"
                  "obstacles|SACAA obstacle export bundled: %s",
                  __DATE__);
    return env->NewStringUTF(buf);
}

// ---------------------------------------------------------------------------
// Phase 2 — aerodrome / helistop overlay JNI surface
// ---------------------------------------------------------------------------
//
// The bundled ZA-aerodromes.csv lives in the APK at
// `assets/ZA-aerodromes.csv`. Generated once by app/scripts/ofmx_to_csv.py
// from the OPMX snapshot. ~460 rows; the file is small enough to use
// AASSET_MODE_BUFFER without the unaligned-hang issue that affects the
// 10.6 MB obstacle CSV (see android-aasset-unaligned-hang memory).
//
// The nativeOnMapTap method is the JNI half of the tap-to-inspect
// feature. It forwards (sx, sy) to Engine::nearestAerodrome, which
// takes the camera mutex, does the Quadtree walk under the lock, and
// returns the closest facility within 40 px. The result is formatted
// as a pipe-delimited string the Java side can split.

JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenAerodromesDatabase(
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
    // The aerodrome CSV is ~30 KB; AASSET_MODE_BUFFER is safe here
    // (no alignment issues at this size).
    AAsset* asset = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_BUFFER);
    if (asset == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenAerodromesDatabase: AAssetManager_open(%s) failed",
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
    return g_engine.openAerodromesDatabaseFromText(text) ? JNI_TRUE : JNI_FALSE;
}

// Async variant — same AASSET_MODE_STREAMING-for-safety pattern as
// the obstacle async loader. The Java worker thread calls this from
// onResume.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenAerodromesDatabaseAsync(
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
    AAsset* asset = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_STREAMING);
    if (asset == nullptr) return JNI_FALSE;
    const off_t size = AAsset_getLength(asset);
    if (size <= 0) { AAsset_close(asset); return JNI_FALSE; }
    std::string text;
    text.resize(static_cast<std::size_t>(size));
    std::size_t off = 0;
    while (off < static_cast<std::size_t>(size)) {
        const int r = AAsset_read(asset, text.data() + off,
                                  static_cast<std::size_t>(size) - off);
        if (r <= 0) break;
        off += static_cast<std::size_t>(r);
    }
    AAsset_close(asset);
    if (off != static_cast<std::size_t>(size)) return JNI_FALSE;
    return g_engine.openAerodromesDatabaseFromText(text) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseAerodromesDatabase(JNIEnv*, jclass) {
    g_engine.closeAerodromesDatabase();
}

// Phase 2 follow-up — SDF atlas loader. The 256x256 RGBA8 binary is
// exactly 262144 bytes (4-byte aligned, so AASSET_MODE_BUFFER is
// safe per the AAsset-unaligned-hang memory; we use STREAMING
// anyway for consistency with the async obstacle/aerodrome loaders
// and to keep the read path uniform across all asset sizes).
//
// Called from a Java worker thread (sdf-atlas-loader), so the EGL
// context may not be current here. The engine caches the bytes in
// pendingSdfAtlas_ and the GL thread's tick() drains them into
// sdfAtlas_.setData() on the next frame. The actual glTexImage2D
// upload happens lazily inside AerodromeRenderer::drawLabels().
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenSdfAtlas(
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
    AAsset* asset = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_STREAMING);
    if (asset == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenSdfAtlas: AAssetManager_open(%s) failed",
                            name.c_str());
        return JNI_FALSE;
    }
    const off_t size = AAsset_getLength(asset);
    // The asset must be EXACTLY 262144 bytes (256x256 RGBA8). Any
    // other size is a hard error — silently accepting the wrong
    // size would mean a truncated or padded atlas and the GL
    // texture upload would be a no-op or a corrupt image.
    constexpr off_t kSdfAtlasBytesExpected = 262144;
    if (size != kSdfAtlasBytesExpected) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeOpenSdfAtlas: %s size=%ld (expected %ld)",
                            name.c_str(), static_cast<long>(size),
                            static_cast<long>(kSdfAtlasBytesExpected));
        AAsset_close(asset);
        return JNI_FALSE;
    }
    std::string bytes;
    bytes.resize(static_cast<std::size_t>(size));
    std::size_t off = 0;
    while (off < static_cast<std::size_t>(size)) {
        const int r = AAsset_read(asset, bytes.data() + off,
                                  static_cast<std::size_t>(size) - off);
        if (r <= 0) break;
        off += static_cast<std::size_t>(r);
    }
    AAsset_close(asset);
    if (off != static_cast<std::size_t>(size)) return JNI_FALSE;
    return g_engine.openSdfAtlasFromBytes(bytes) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseSdfAtlas(JNIEnv*, jclass) {
    g_engine.closeSdfAtlas();
}

// Step 12 (resumed) — ownship icon PNG loader.
//
// Loads the airplane icon PNG from the APK assets via AAssetManager
// and hands the raw bytes to g_engine.openOwnshipIconFromBytes().
// The engine decodes the PNG + uploads the GL texture on the next
// tick() / first drawFrame(). The AAsset read uses STREAMING mode +
// chunked loop (per the android-aasset-unaligned-hang memory) to
// avoid the buffer-mode single-shot hang on assets whose APK-stored
// size isn't 4-byte aligned.
//
// We cap the asset size defensively at 256 KB — the icon should
// be < 30 KB. Larger assets are rejected to avoid unbounded memory
// growth on a bad asset.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeSetOwnshipIcon(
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
    AAsset* asset = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_STREAMING);
    if (asset == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeSetOwnshipIcon: AAssetManager_open(%s) failed",
                            name.c_str());
        return JNI_FALSE;
    }
    const off_t size = AAsset_getLength(asset);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "nativeSetOwnshipIcon: %s opened, size=%ld",
                        name.c_str(), static_cast<long>(size));
    // Defensive cap — icon is < 30 KB; anything bigger is a misuse.
    constexpr off_t kOwnshipIconBytesMax = 256 * 1024;
    if (size <= 0 || size > kOwnshipIconBytesMax) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeSetOwnshipIcon: %s size=%ld (out of range)",
                            name.c_str(), static_cast<long>(size));
        AAsset_close(asset);
        return JNI_FALSE;
    }
    std::string bytes;
    bytes.resize(static_cast<std::size_t>(size));
    std::size_t off = 0;
    while (off < static_cast<std::size_t>(size)) {
        const int r = AAsset_read(asset, bytes.data() + off,
                                  static_cast<std::size_t>(size) - off);
        if (r <= 0) break;
        off += static_cast<std::size_t>(r);
    }
    AAsset_close(asset);
    if (off != static_cast<std::size_t>(size)) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "nativeSetOwnshipIcon: short read, got %zu of %zu",
                            off, static_cast<std::size_t>(size));
        return JNI_FALSE;
    }
    const bool ok = g_engine.openOwnshipIconFromBytes(bytes);
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "nativeSetOwnshipIcon: hand-off %s",
                        ok ? "OK" : "FAILED");
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseOwnshipIcon(JNIEnv*, jclass) {
    g_engine.closeOwnshipIcon();
}

JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeAerodromesState(JNIEnv* env, jclass) {
    if (!g_engine.isGlReady()) {
        return env->NewStringUTF("engine-not-ready");
    }
    const auto s = g_engine.aerodromesState();
    char buf[96];
    std::snprintf(buf, sizeof(buf),
                  "aerodromes: %u visible / %u total",
                  static_cast<unsigned>(s.visible),
                  static_cast<unsigned>(s.total));
    return env->NewStringUTF(buf);
}

// Tap-to-inspect. Returns a pipe-delimited jstring on hit:
//   "ICAO|NAME|LAT|LON|TYPE|ELEVFT"
// Returns nullptr on miss. Pipe is the project's preferred delimiter
// for structured JNI returns — see nativeCameraState et al. for
// the analogous jdoubleArray pattern (this method returns a string
// because the data is a mix of numerics and text; the jdoubleArray
// form would require an additional String round-trip for the ICAO
// + name + type on the Java side).
//
// Format choice: 6 fields, fixed order. Java side splits with
// `String.split("\\|")` and writes to 4 TextViews (name, ICAO,
// coords, meta).
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeOnMapTap(JNIEnv* env, jclass,
                                                 jdouble sx, jdouble sy) {
    aviation::core::Engine::NearestAerodromeResult r;
    if (!g_engine.nearestAerodrome(static_cast<double>(sx),
                                   static_cast<double>(sy), r)) {
        return nullptr;
    }
    char buf[192];
    std::snprintf(buf, sizeof(buf), "%s|%s|%.4f|%.4f|%s|%d",
                  r.icao, r.name, r.latDD, r.lonDD, r.type, r.elevFt);
    return env->NewStringUTF(buf);
}

// ---------------------------------------------------------------------------
// Phase E — navaids (VOR / DME / NDB) JNI surface
// ---------------------------------------------------------------------------
//
// Mirrors the aerodrome JNI surface above. The ZA-navaids.csv asset
// is small (~3 KB) but the STREAMING + chunked read pattern is the
// project's safer default and keeps the read path uniform across all
// assets (per the AAsset-unaligned-hang memory).

JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenNavaidsDatabaseAsync(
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
    AAsset* asset = AAssetManager_open(mgr, name.c_str(), AASSET_MODE_STREAMING);
    if (asset == nullptr) return JNI_FALSE;
    const off_t size = AAsset_getLength(asset);
    if (size <= 0) { AAsset_close(asset); return JNI_FALSE; }
    std::string text;
    text.resize(static_cast<std::size_t>(size));
    std::size_t off = 0;
    while (off < static_cast<std::size_t>(size)) {
        const int r = AAsset_read(asset, text.data() + off,
                                  static_cast<std::size_t>(size) - off);
        if (r <= 0) break;
        off += static_cast<std::size_t>(r);
    }
    AAsset_close(asset);
    if (off != static_cast<std::size_t>(size)) return JNI_FALSE;
    return g_engine.openNavaidsDatabaseFromText(text) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeCloseNavaidsDatabase(JNIEnv*, jclass) {
    g_engine.closeNavaidsDatabase();
}

JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeNavaidsState(JNIEnv* env, jclass) {
    if (!g_engine.isGlReady()) {
        return env->NewStringUTF("engine-not-ready");
    }
    const auto s = g_engine.navaidsState();
    char buf[96];
    std::snprintf(buf, sizeof(buf),
                  "navaids: %u visible / %u total",
                  static_cast<unsigned>(s.visible),
                  static_cast<unsigned>(s.total));
    return env->NewStringUTF(buf);
}

// Tap-to-inspect for the navaid layer. Returns a pipe-delimited
// jstring on hit:
//   "IDENT|NAME|FREQ_KHZ|LAT|LON|TYPE"
// Returns nullptr on miss. FREQ_KHZ is the integer kHz (e.g. 115200
// for JSV at 115.2 MHz) so the Java side can format it as
// "115.20 MHz" for VOR/DME or "345 kHz" for NDB depending on type.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeOnNavaidTap(JNIEnv* env, jclass,
                                                    jdouble sx, jdouble sy) {
    aviation::core::Engine::NearestNavaidResult r;
    if (!g_engine.nearestNavaid(static_cast<double>(sx),
                                static_cast<double>(sy), r)) {
        return nullptr;
    }
    char buf[192];
    std::snprintf(buf, sizeof(buf), "%s|%s|%d|%.4f|%.4f|%s",
                  r.ident, r.name, r.frequency, r.latDD, r.lonDD, r.type);
    return env->NewStringUTF(buf);
}

// ---------------------------------------------------------------------------
// Step 12 — ownship tracking JNI surface
// ---------------------------------------------------------------------------
//
// Pushes the latest GPS + compass reading from `LocationProvider.java`
// into the engine, and exposes the two toggles (follow mode +
// orientation mode) plus three telemetry getters used by the status
// overlay. The string getters follow a fixed-size `char buf[160]`
// formatted with `snprintf` pattern.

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

// Altitude-only writer. Called by the Java LocationProvider
// from onLocationChanged with the metres → feet-converted
// altitude. Splitting altitude into its own JNI entry point
// avoids changing the 5-arg nativeSetOwnship signature, which
// keeps the existing C++ host tests, JNI, and Java surface
// untouched. Without this writer, the ownship altitude
// stays at 0.0 ft, the alert classifier computes a negative
// clearance against every in-cone obstacle, and every alert
// fires RED (the spec §1.4 violation this writer was added
// to fix).
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetOwnshipAltitude(JNIEnv*, jclass,
                                                           jdouble altitudeMSLFt) {
    g_engine.setOwnshipAltitude(static_cast<double>(altitudeMSLFt));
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

// ---------------------------------------------------------------------
// Filter surface — JNI bridge for FilterSidePanel
// ---------------------------------------------------------------------
//
// The Java Filter panel drives the engine's layer / per-type masks
// through these four entry points. layerId maps to Engine::LayerId
// (Airspace=0, Obstacles=1, Aerodromes=2, Helistops=3, Navaids=4,
// Ownship=5). obstacleTypeMask and navaidTypeMask use
// the same bit layout as the Java Filter panel — see
// FilterSidePanel.java for the constant definitions.

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetLayerEnabled(JNIEnv*, jclass,
                                                        jint layerId,
                                                        jboolean enabled) {
    using LayerId = aviation::core::Engine::LayerId;
    if (layerId < 0 || layerId >= static_cast<jint>(LayerId::Count)) return;
    g_engine.setLayerEnabled(static_cast<LayerId>(layerId),
                              enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetLayerMask(JNIEnv*, jclass,
                                                     jint mask) {
    g_engine.setLayerMask(static_cast<std::uint32_t>(mask));
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetObstacleTypeFilter(JNIEnv*, jclass,
                                                              jint mask) {
    g_engine.setObstacleTypeFilter(static_cast<std::uint32_t>(mask));
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetAerodromeTypeFilter(JNIEnv*, jclass,
                                                               jint mask) {
    g_engine.setAerodromeTypeFilter(static_cast<std::uint32_t>(mask));
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetNavaidTypeFilter(JNIEnv*, jclass,
                                                            jint mask) {
    g_engine.setNavaidTypeFilter(static_cast<std::uint32_t>(mask));
}

// Flight plan surface — Java owns the JSON storage and pushes the
// full plan list (a flat int/float array) down on every change.
// Layout per plan:
//   name: jstring (length-prefixed UTF-8; the helper does the read)
//   id:   jint (1-based; 0 is reserved for "no plan")
//   npts: jint (number of points)
//   pts:  npts * 2 jdoubles (latDD, lonDD, latDD, lonDD, ...)
// Three flat arrays are passed in parallel — names, ids, ptCounts,
// plus a single jdoubleArray that holds the lat/lon pairs for ALL
// plans concatenated. The split keeps the call count low without
// baking the JSON into the engine.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetFlightPlans(JNIEnv* env, jclass,
                                                       jobjectArray names,
                                                       jintArray ids,
                                                       jintArray ptCounts,
                                                       jdoubleArray ptsFlat) {
    if (names == nullptr || ids == nullptr
        || ptCounts == nullptr || ptsFlat == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, "FlightPlanJNI",
            "setFlightPlans: null array");
        return;
    }
    const jsize planCount = env->GetArrayLength(names);
    if (planCount != env->GetArrayLength(ids)
        || planCount != env->GetArrayLength(ptCounts)) return;
    jint* idsArr     = env->GetIntArrayElements(ids, nullptr);
    jint* countsArr  = env->GetIntArrayElements(ptCounts, nullptr);
    jdouble* ptsArr  = env->GetDoubleArrayElements(ptsFlat, nullptr);
    if (idsArr == nullptr || countsArr == nullptr || ptsArr == nullptr) {
        if (idsArr)    env->ReleaseIntArrayElements(ids, idsArr, JNI_ABORT);
        if (countsArr) env->ReleaseIntArrayElements(ptCounts, countsArr, JNI_ABORT);
        if (ptsArr)    env->ReleaseDoubleArrayElements(ptsFlat, ptsArr, JNI_ABORT);
        return;
    }
    std::vector<aviation::geo::FlightPlan> plans;
    plans.reserve(static_cast<std::size_t>(planCount));
    std::size_t cursor = 0;
    const jsize ptsTotal = env->GetArrayLength(ptsFlat);
    for (jsize i = 0; i < planCount; ++i) {
        aviation::geo::FlightPlan p{};
        p.id = static_cast<std::uint32_t>(idsArr[i]);
        const jstring jname = static_cast<jstring>(env->GetObjectArrayElement(names, i));
        if (jname != nullptr) {
            const char* cname = env->GetStringUTFChars(jname, nullptr);
            if (cname != nullptr) {
                p.name = cname;
                env->ReleaseStringUTFChars(jname, cname);
            }
            env->DeleteLocalRef(jname);
        }
        const jint npts = countsArr[i];
        if (npts < 0 || npts > static_cast<jint>(aviation::geo::kMaxPointsPerPlan)) {
            continue;
        }
        const std::size_t need = static_cast<std::size_t>(npts) * 2u;
        if (cursor + need > static_cast<std::size_t>(ptsTotal)) {
            break; // truncated; skip the rest
        }
        p.points.reserve(static_cast<std::size_t>(npts));
        for (jint k = 0; k < npts; ++k) {
            aviation::geo::FlightPlanPoint pt{};
            pt.latDD = ptsArr[cursor + static_cast<std::size_t>(k) * 2u];
            pt.lonDD = ptsArr[cursor + static_cast<std::size_t>(k) * 2u + 1u];
            p.points.push_back(pt);
        }
        cursor += need;
        plans.push_back(std::move(p));
    }
    env->ReleaseIntArrayElements(ids, idsArr, JNI_ABORT);
    env->ReleaseIntArrayElements(ptCounts, countsArr, JNI_ABORT);
    env->ReleaseDoubleArrayElements(ptsFlat, ptsArr, JNI_ABORT);
    __android_log_print(ANDROID_LOG_INFO, "FlightPlanJNI",
        "setFlightPlans: %d plan(s) pushed to engine", planCount);
    g_engine.setFlightPlans(plans);
}

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetActiveFlightPlan(JNIEnv*, jclass,
                                                            jint id) {
    __android_log_print(ANDROID_LOG_INFO, "FlightPlanJNI",
        "setActiveFlightPlan: id=%d", id);
    g_engine.setActiveFlightPlan(static_cast<std::uint32_t>(id));
}

// Telemetry string for the ownship status line. Format:
//   "ownship: lat, lon  hd=DDD.D°  sp=SSS.SSm/s  alt=AAAAAA.Aft"
// Returns "ownship: --" before the first GPS fix lands.
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeOwnshipState(JNIEnv* env, jclass) {
    const aviation::geo::OwnshipState s = g_engine.ownshipState();
    if (!s.valid) {
        return env->NewStringUTF("ownship: --");
    }
    char buf[200];
    std::snprintf(buf, sizeof(buf),
                  "ownship: %.4f, %.4f  hd=%05.1f°  sp=%05.1fm/s  alt=%07.1fft",
                  s.lat, s.lon, s.headingDeg, s.speedMps, s.altitudeMSLFt);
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

// Forward projection: lat/lon -> viewport pixel. Mirrors
// nativeScreenToLatLon above; used by the Java
// BoundingBoxOverlayView to position the green persistent
// download-highlight bbox as the camera pans / zooms.
JNIEXPORT jdoubleArray JNICALL
Java_com_openflightp_MainActivity_nativeLatLonToScreen(JNIEnv* env, jclass,
                                                      jdouble lat, jdouble lon) {
    double sx = 0.0, sy = 0.0;
    g_engine.latLonToScreen(static_cast<double>(lat),
                            static_cast<double>(lon),
                            sx, sy);
    jdoubleArray arr = env->NewDoubleArray(2);
    if (arr == nullptr) return nullptr;
    jdouble tmp[2] = {sx, sy};
    env->SetDoubleArrayRegion(arr, 0, 2, tmp);
    return arr;
}

// Cone-only isotropic forward projection: rotate-first-then-aspect,
// so the cone triangle stays isoceles on portrait viewports. Used
// by ConeOverlayView's Java projector only. Returns null on
// engine-not-ready (mirrors nativeLatLonToScreen above).
JNIEXPORT jdoubleArray JNICALL
Java_com_openflightp_MainActivity_nativeLatLonToScreenIsotropic(
        JNIEnv* env, jclass, jdouble lat, jdouble lon) {
    double sx = 0.0, sy = 0.0;
    g_engine.latLonToScreenIsotropic(static_cast<double>(lat),
                                     static_cast<double>(lon),
                                     sx, sy);
    jdoubleArray arr = env->NewDoubleArray(2);
    if (arr == nullptr) return nullptr;
    jdouble tmp[2] = {sx, sy};
    env->SetDoubleArrayRegion(arr, 0, 2, tmp);
    return arr;
}

// Quadtree query for the alerts feature. Fills the four parallel
// Java arrays with every obstacle whose AABB intersects the cone
// AABB. Returns the count actually written. Cap is the engine's
// kMaxVisibleObstacles (512) — the caller must pre-allocate arrays
// of that length. Out-of-bounds entries beyond `count` are
// undefined. Returns -2 if the caller didn't pre-allocate enough.
// Type is NOT returned — the Java side resolves it from the id via
// the same per-type bit table the Filter panel uses.
JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeGetObstaclesInCone(
    JNIEnv* env, jclass,
    jdouble minLat, jdouble minLon,
    jdouble maxLat, jdouble maxLon,
    jintArray    idsOut,
    jdoubleArray latOut, jdoubleArray lonOut,
    jdoubleArray heightMSLOut) {
    std::vector<aviation::geo::ObstacleInfo> hits;
    const std::size_t n = g_engine.obstaclesInBbox(
        static_cast<double>(minLat), static_cast<double>(maxLat),
        static_cast<double>(minLon), static_cast<double>(maxLon),
        hits);
    if (n == 0) return 0;
    const jsize cap = env->GetArrayLength(idsOut);
    const jsize want = static_cast<jsize>(n);
    if (want > cap) return -2;       // caller didn't pre-allocate 512
    std::vector<jint>    jids(n);
    std::vector<jdouble> jlat(n), jlon(n), jh(n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& o = hits[i];
        jids[i] = static_cast<jint>(o.id);
        jlat[i] = o.latDD;
        jlon[i] = o.lonDD;
        jh[i]   = o.heightMSLFt;
    }
    env->SetIntArrayRegion(idsOut,      0, want, jids.data());
    env->SetDoubleArrayRegion(latOut,    0, want, jlat.data());
    env->SetDoubleArrayRegion(lonOut,    0, want, jlon.data());
    env->SetDoubleArrayRegion(heightMSLOut, 0, want, jh.data());
    return static_cast<jint>(want);
}

} // extern "C"
