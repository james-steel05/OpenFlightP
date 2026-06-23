// native-lib.cpp — JNI handshake + storage surface (M1 / Step 1, M2 / Step 2)
//
// Satisfies: project_plan_scope.md §3 (Java Native Interface bridge)
//            build_plan.md §3 Step 1 + Step 2
//            requirements_spec.md §3.2 (Requirements Traceability — file tag)
//
// M1 wires the JNI handshake the Kotlin/Java wrapper uses to confirm
// the C++ toolchain produced a loadable shared object.
//
// M2 extends the JNI surface to expose the storage layer (offline
// store, session cache, network fetcher, tile router) to the Java
// MainActivity. The Java side calls nativeSetHttpClient once at
// startup to hand the C++ NetworkFetcher a global ref to the Kotlin
// HttpClient, then nativeOpenOfflineStore / nativeOpenSessionCache to
// open the local data files.

#include <jni.h>
#include <android/log.h>
#include <cstdint>
#include <string>

#include "core/Engine.hpp"
#include "storage/CacheManager.hpp"
#include "storage/NetworkFetcher.hpp"
#include "storage/OfflineStore.hpp"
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

} // extern "C"
