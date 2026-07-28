// TileFetchWorker.cpp — implementation. See TileFetchWorker.hpp for
// the design.

#include "geo/TileFetchWorker.hpp"

#include "geo/PngDecoder.hpp"
#include "geo/TileFetchQueue.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#include <pthread.h>
#endif

#include "storage/NetworkFetcher.hpp"
#include "storage/OfflineStore.hpp"
#include "storage/SessionCache.hpp"
#include "storage/TileProvider.hpp"

// Process-wide storage backends. Declared extern in Engine.cpp too;
// duplicated here because TileFetchWorker.cpp doesn't include
// Engine.cpp. The Engine-owned TileProvider is a different instance
// but routes to the same singletons.
extern aviation::storage::OfflineStore   g_offlineStore;
extern aviation::storage::SessionCache   g_sessionCache;
extern aviation::storage::NetworkFetcher g_networkFetcher;

namespace aviation::geo {

#if !defined(AVIATION_HOST_BUILD)
namespace {
constexpr const char* kLogTag = "AviationTileFetch";
} // namespace
#endif

TileFetchWorker::TileFetchWorker() noexcept = default;

TileFetchWorker::~TileFetchWorker() noexcept {
    requestStop();
    join();
}

bool TileFetchWorker::start(TileFetchQueue* queue,
                            PngDecoder* decoder) noexcept {
    if (started_) return true;
    if (queue == nullptr || decoder == nullptr) return false;

    queue_   = queue;
    decoder_ = decoder;
    started_ = true;
    thread_  = std::thread([this] { run(); });
    return true;
}

void TileFetchWorker::requestStop() noexcept {
    if (queue_ != nullptr) queue_->stop();
}

void TileFetchWorker::join() noexcept {
    if (thread_.joinable()) {
        thread_.join();
    }
    // Reset started_ so the next Engine::initGl() (after a HOME/resume
    // cycle destroyed the EGL context) can spin up a fresh worker
    // thread on the same queue + decoder. Without this, start()
    // returns true without doing anything because it has the same
    // started_==true early-return on line 44, and the cache stays
    // empty forever — every drawFrame skips every tile (no textures,
    // no fetcher) and the user sees a black map. See Engine::shutdownGl
    // for the matching tear-down + the re-entry path in Engine::initGl
    // (`else { ... re-attach }`) which now also restarts the worker.
    started_ = false;
}

void TileFetchWorker::run() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // pthread_setname_np so logcat and 'ps -T' can identify this
    // thread. The name shows up in ANR traces and is useful when
    // correlating a lag spike with a stuck network fetch. Android's
    // pthread_setname_np truncates to 15 chars; pick a name that
    // fits (no truncation warning, fully descriptive). Log the
    // return value so a silent failure (some Android kernels refuse
    // to rename certain threads) is visible in logcat.
    const int rc = pthread_setname_np(pthread_self(), "OF-TileFetch");
    if (rc != 0) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "pthread_setname_np returned %d", rc);
    }

    // The worker calls NetworkFetcher::fetch, which uses
    // jvm_->GetEnv(). On a non-Android-managed thread, that
    // returns JNI_EDETACHED and the fetch silently fails. So
    // we must attach.
    JavaVM* jvm = g_networkFetcher.getJavaVM();
    JNIEnv* env = nullptr;
    if (jvm != nullptr) {
        const jint r = jvm->AttachCurrentThread(&env, nullptr);
        if (r != JNI_OK || env == nullptr) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "AttachCurrentThread failed (rc=%d); "
                                "worker will not fetch from network", r);
            jvm = nullptr; // skip DetachCurrentThread at exit
        }
    } else {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "no JavaVM available; worker runs but "
                            "network fetches will be no-ops");
    }
#endif

    // Local TileProvider instance for this thread. It routes to
    // the same global backends (offline, session, network) that
    // the GL thread uses — the backends are thread-safe (the
    // OfflineStore's SqliteDb is in SQLITE_THREADSAFE=1 mode,
    // SessionCache is the same, NetworkFetcher is per-instance
    // but stateless across calls).
    aviation::storage::TileProvider provider;
    provider.attach(&g_offlineStore, &g_sessionCache, &g_networkFetcher);

    while (true) {
        aviation::storage::TileKey key;
        std::uint64_t gen = 0;
        if (!queue_->tryClaim(key, gen)) {
            // Stop signal or spurious wakeup with empty queue.
            break;
        }
        if (queue_->stopped()) break;

        // 1. Fetch bytes (offline -> session -> network).
        aviation::storage::TileBlob blob = provider.fetch(key);

        // 2. Decode the bytes into RGBA.
        TileReadyEntry entry;
        entry.key         = key;
        entry.generation  = gen;
        entry.w           = 0;
        entry.h           = 0;
        if (!blob.bytes.empty()) {
            const bool ok = decoder_->decode(
                    blob.bytes.data(), blob.bytes.size(),
                    entry.rgba, entry.w, entry.h);
            if (!ok) {
                // Decode failed. Drop the entry — the GL thread
                // will keep the tile as "not yet ready" and the
                // next visible-tile set will re-enqueue it.
                // (Better than publishing a 0×0 texture that
                // would crash the GL upload.)
                continue;
            }
        }
        if (entry.w == 0 || entry.h == 0) {
            // No bytes (offline + cache + network all missed) or
            // decode produced zero size. Drop.
            continue;
        }

        // 3. Publish. publishReady drops the entry if the
        // generation went stale in the meantime (i.e. the user
        // panned while we were fetching).
        queue_->publishReady(std::move(entry));
    }

#if !defined(AVIATION_HOST_BUILD)
    if (jvm != nullptr) {
        jvm->DetachCurrentThread();
    }
#endif
}

} // namespace aviation::geo
