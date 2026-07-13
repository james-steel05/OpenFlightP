// TileFetchWorker.hpp — owns the async tile-fetch worker thread.
//
// The worker thread:
//   1. Pops a claimed key from the TileFetchQueue.
//   2. Calls TileProvider::fetch(key) (offline -> session -> network).
//   3. Calls PngDecoder::decode(bytes) to get the RGBA pixels.
//   4. Calls TileFetchQueue::publishReady({key, gen, rgba, w, h}).
//
// JNI: the worker calls NetworkFetcher::fetch (via TileProvider),
// which calls jvm_->GetEnv(...). On a non-Android-managed thread
// that returns JNI_EDETACHED. The worker therefore MUST call
// jvm_->AttachCurrentThread at the start of run() and
// DetachCurrentThread at the end. The JavaVM is fetched from
// the existing NetworkFetcher singleton (it already stores one
// for the GL-thread path).
//
// Thread name: the worker sets its OS thread name to
// "OF-TileFetch" via pthread_setname_np so logcat /
// ps can identify it. (Android truncates pthread thread names to
// 15 chars; "OpenFlightP-TileFetch" is 19 and gets cut off to
// "OpenFlightP-TileF".)

#pragma once

#include <atomic>
#include <jni.h>
#include <thread>

namespace aviation::geo {

class TileFetchQueue;
class PngDecoder;

class TileFetchWorker {
public:
    TileFetchWorker() noexcept;
    ~TileFetchWorker() noexcept;

    TileFetchWorker(const TileFetchWorker&)            = delete;
    TileFetchWorker& operator=(const TileFetchWorker&) = delete;

    // Start the worker thread. The thread will:
    //   - attach to the JVM (via the global NetworkFetcher)
    //   - claim keys from `queue`
    //   - decode them with `decoder`
    //   - publish to `queue`
    // Both pointers must outlive the worker; the worker does NOT own
    // them.
    //
    // Returns false if the JVM is not available (the global
    // NetworkFetcher is not attached to a HttpClient) — in that
    // case the worker never starts and `join()` is a no-op. The
    // engine falls back to synchronous fetches (the old behaviour)
    // in this case, so the user still sees a map, just with the
    // old lag.
    bool start(TileFetchQueue* queue, PngDecoder* decoder) noexcept;

    // Signal the worker to stop. The worker will exit its loop
    // after the current fetch+decode finishes (no mid-flight kill;
    // a tile that's already in flight is allowed to complete so we
    // don't leak the JNI local ref).
    void requestStop() noexcept;

    // Join the worker thread. Safe to call multiple times.
    void join() noexcept;

    bool isRunning() const noexcept { return thread_.joinable(); }

private:
    void run() noexcept;

    TileFetchQueue* queue_   = nullptr;
    PngDecoder*     decoder_ = nullptr;
    std::thread     thread_;
    bool            started_ = false;
};

} // namespace aviation::geo
