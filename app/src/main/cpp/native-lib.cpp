// native-lib.cpp — JNI handshake + storage + parser + render-loop surface
//                  (M1 / Step 1, M2 / Step 2, M3 / Step 3, M4 / Step 6, M5 / Step 7)
//
// Satisfies: project_plan_scope.md §3 (Java Native Interface bridge)
//            build_plan.md §3 Step 1 + Step 2 + Step 3 + Step 6 + Step 7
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

#include <jni.h>
#include <GLES3/gl3.h>
#include <android/native_window.h>
#include <android/log.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/Engine.hpp"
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

namespace {

// Android log tag for native-side diagnostics.
constexpr const char* kLogTag = "AviationEngineJNI";

// Process-wide storage backends. Their lifetime is exactly the process
// lifetime: they are constructed lazily by their first attach/open
// call and stay alive until the JVM unloads the library.
aviation::storage::OfflineStore    g_offlineStore;
aviation::storage::SessionCache    g_sessionCache;
aviation::storage::NetworkFetcher  g_networkFetcher;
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

// Fetch a tile. Returns null on miss at every routing level.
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
        aviation::geometry::Tessellator::trianguateFlat(a);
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
// matches the project convention of South-positive latitude — into
// a fresh MBTiles container at `outputPath`. Returns the number of
// tiles successfully written (>= 0), or a negative error code:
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
// (South-positive latitude, East-positive longitude). Returns the
// bilinear-interpolated ground elevation in meters, or NaN if the
// point falls outside every loaded tile, or all four surrounding
// samples are voids.
JNIEXPORT jdouble JNICALL
Java_com_openflightp_MainActivity_nativeQueryElevation(JNIEnv*, jclass,
                                                       jdouble lat, jdouble lon) {
    return g_elevation.queryElevation(static_cast<double>(lat),
                                      static_cast<double>(lon));
}

// ---------------------------------------------------------------------------
// M5 — Engine render-loop surface (Step 7)
// ---------------------------------------------------------------------------

// Initialise the EGL/GL ES 3.00 context. `nativeWindowPtr` is the raw
// `ANativeWindow*` pointer supplied by the Android SurfaceHolder (cast
// to jlong at the call site). Returns JNI_TRUE on success.
//
// On host builds (or any non-Android context) this returns JNI_FALSE.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeInitGl(JNIEnv*, jclass,
                                               jint width, jint height,
                                               jlong nativeWindowPtr) {
    ANativeWindow* win = reinterpret_cast<ANativeWindow*>(
        static_cast<std::uintptr_t>(nativeWindowPtr));
    return g_engine.initGl(static_cast<std::uint32_t>(width),
                           static_cast<std::uint32_t>(height),
                           win) ? JNI_TRUE : JNI_FALSE;
}

// Resize the viewport. No-op if the engine has no GL.
JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeResizeGl(JNIEnv*, jclass,
                                                 jint width, jint height) {
    if (!g_engine.isGlReady()) return;
    // EGL surface is already the right size when ANativeWindow is
    // updated by the SurfaceHolder; the viewport is what matters.
    glViewport(0, 0, static_cast<GLsizei>(width),
               static_cast<GLsizei>(height));
}

// Draw one test triangle and return JNI_TRUE on success.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeDrawTestTriangle(JNIEnv*, jclass) {
    return g_engine.drawTestTriangle() ? JNI_TRUE : JNI_FALSE;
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

} // extern "C"
