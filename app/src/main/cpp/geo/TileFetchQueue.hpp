// TileFetchQueue.hpp — thread-safe tile request + ready queue.
//
// Used by the async tile-fetch worker (TileFetchWorker) to decouple
// network I/O from the GL thread. The contract:
//
//   GL thread                          Worker thread
//   ----------                         -------------
//   enqueueRequest(key, gen)
//                                     tryClaim(key) -> bool
//                                     (one per claimed key)
//                                     fetch + decode (slow, off-thread)
//                                     publishReady(key, gen, rgba, w, h)
//   flushReady()  (once per frame)
//   -> for each ready entry:
//        if (gen stale) drop
//        else: glGenTextures, glTexImage2D, insert into LRU
//
// `gen` is the camera-generation at enqueue time. Entries with a
// generation older than the current generation are dropped at
// flush time (cheap "cancel on pan" — no per-tile fetcher
// teardown needed).
//
// The queue is bounded:
//   - in_flight: 128 unique keys (deduplicated)
//   - ready:     32 entries (oldest dropped on overflow)
//
// 128 in-flight is enough for a 5×5 visible set + generous
// prefetch; 32 ready is enough for ~1 frame's worth of texture
// uploads at the engine's draw rate.

#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "storage/TileTypes.hpp"

namespace aviation::geo {

class PngDecoder;

struct TileReadyEntry {
    aviation::storage::TileKey  key;
    std::uint64_t               generation = 0;
    std::vector<std::uint8_t>   rgba;
    std::uint32_t               w = 0;
    std::uint32_t               h = 0;
};

class TileFetchQueue {
public:
    // Bounds (compile-time so test code can use them too).
    static constexpr std::size_t kMaxInFlight = 128;
    static constexpr std::size_t kMaxReady    = 32;

    TileFetchQueue() noexcept = default;
    ~TileFetchQueue() noexcept = default;

    TileFetchQueue(const TileFetchQueue&)            = delete;
    TileFetchQueue& operator=(const TileFetchQueue&) = delete;

    // GL thread: enqueue a request if not already in-flight. Returns
    // true if newly enqueued, false if the key is already pending.
    // `generation` is the camera generation at enqueue time.
    bool enqueueRequest(const aviation::storage::TileKey& key,
                        std::uint64_t generation) noexcept;

    // Worker thread: pop a claimed key. Returns true and fills `outKey`
    // + `outGeneration` on success; returns false if the queue is
    // empty OR the worker has been told to stop.
    bool tryClaim(aviation::storage::TileKey& outKey,
                  std::uint64_t& outGeneration) noexcept;

    // Worker thread: publish a decoded tile. Pushes onto the ready
    // queue; if the ready queue is full, the OLDEST entry is dropped
    // (better to show fresh tiles than stale ones).
    void publishReady(TileReadyEntry entry) noexcept;

    // GL thread: bump the camera generation. Used to invalidate
    // in-flight + ready entries from before the camera change.
    void bumpGeneration() noexcept;

    // GL thread: current generation. After the camera changes,
    // in-flight entries with a lower generation are dropped at
    // publish time (or upload time, whichever comes first).
    std::uint64_t currentGeneration() const noexcept;

    // GL thread: drain all ready entries whose generation matches
    // `currentGeneration()`. Stale entries are dropped. The drained
    // entries are appended to `out` (caller-provided vector, not
    // cleared). The function notifies the worker that space is
    // available in the ready queue before returning.
    void drainReady(std::vector<TileReadyEntry>& out) noexcept;

    // Worker thread: stop flag. After this returns true, tryClaim
    // returns false and the worker should exit its loop.
    void stop() noexcept;
    bool stopped() const noexcept;

    // GL thread: clear the stop flag so the queue can be reused by a
    // future worker (typically after Engine::shutdownGl -> Engine::initGl
    // re-entry). Called from Engine::initGl on the re-entry path
    // BEFORE TileFetchWorker::start() spins up the new thread, so the
    // worker's first tryClaim() succeeds. No-op when the queue is not
    // actually stopped, so it's safe to call unconditionally on re-entry.
    void resetStop() noexcept;

    // GL thread: block until at least one ready entry is available
    // OR the worker is stopped. Used by the flushReady path so the
    // GL thread doesn't busy-spin when nothing is happening.
    void waitForReady() noexcept;

    // Test/observability: how many keys are currently in-flight.
    std::size_t inFlightCount() const noexcept;
    std::size_t readyCount() const noexcept;

private:
    mutable std::mutex      mtx_;
    std::condition_variable cv_;
    bool                    stop_         = false;
    std::uint64_t           generation_   = 0;

    // In-flight dedupe set. Map key -> generation-at-enqueue.
    // Capped at kMaxInFlight; if full, the new key is dropped (the
    // GL thread will see the existing request).
    std::unordered_map<aviation::storage::TileKey, std::uint64_t,
                       aviation::storage::TileKeyHash> inFlight_;

    // FIFO ready queue. Drained by the GL thread.
    std::vector<TileReadyEntry> ready_;
};

} // namespace aviation::geo
