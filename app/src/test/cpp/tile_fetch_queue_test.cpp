// tile_fetch_queue_test.cpp — host-side verification of the
// TileFetchQueue contract. The queue is the GL/worker bridge for the
// async tile fetch path (Step 13).
//
// Properties verified:
//   (1) enqueue + tryClaim dedupe — second enqueue for the same key
//       returns false (no double-fetch).
//   (2) tryClaim blocks on empty queue until something is enqueued OR
//       stop() is called.
//   (3) publishReady + drainReady preserve FIFO order.
//   (4) bumpGeneration invalidates in-flight and ready entries — the
//       GL thread drains a clean queue after the bump.
//   (5) ready-queue overflow drops the oldest entry.
//   (6) requestStop wakes a blocked worker; subsequent tryClaim
//       returns false and stopped() returns true.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <thread>
#include <vector>

#include "geo/TileFetchQueue.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::TileFetchQueue;
using aviation::geo::TileReadyEntry;
using aviation::storage::TileKey;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

TileKey makeKey(std::uint32_t x) {
    return TileKey{11, x, 0};
}
} // namespace

int main() {
    // (1) enqueue + tryClaim dedupe.
    {
        TileFetchQueue q;
        const TileKey k = makeKey(1);
        CHECK(q.enqueueRequest(k, 0), "first enqueue ok");
        CHECK(!q.enqueueRequest(k, 0), "second enqueue dedupes");
        CHECK(q.inFlightCount() == 1, "inFlightCount 1");
        TileKey outK; std::uint64_t outG = 0;
        CHECK(q.tryClaim(outK, outG), "claim returns true");
        CHECK(outK == k, "claimed key matches");
        CHECK(q.inFlightCount() == 0, "inFlightCount 0 after claim");
        q.stop();
    }

    // (2) tryClaim blocks on empty queue; wake on enqueue.
    {
        TileFetchQueue q;
        const TileKey k = makeKey(2);
        std::atomic<bool> claimed{false};
        TileKey outK; std::uint64_t outG = 0;
        std::thread worker([&] {
            claimed.store(q.tryClaim(outK, outG));
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(!claimed.load(), "claim still blocked on empty queue");
        q.enqueueRequest(k, 0);
        worker.join();
        CHECK(claimed.load(), "claim unblocked after enqueue");
        CHECK(outK == k, "claim got enqueued key");
        q.stop();
    }

    // (3) publishReady + drainReady preserve order; both at the same
    //     generation are drained together.
    {
        TileFetchQueue q;
        const std::uint64_t gen = q.currentGeneration();
        const TileKey k1 = makeKey(10);
        const TileKey k2 = makeKey(11);
        TileReadyEntry e1;
        e1.key = k1; e1.generation = gen; e1.w = 1; e1.h = 1; e1.rgba = {1};
        TileReadyEntry e2;
        e2.key = k2; e2.generation = gen; e2.w = 1; e2.h = 1; e2.rgba = {2};
        q.publishReady(std::move(e1));
        q.publishReady(std::move(e2));
        std::vector<TileReadyEntry> out;
        q.drainReady(out);
        CHECK(out.size() == 2, "drain returned 2");
        CHECK(out[0].key == k1, "FIFO order preserved (1st)");
        CHECK(out[1].key == k2, "FIFO order preserved (2nd)");
        q.stop();
    }

    // (4) bumpGeneration invalidates ready entries with the old gen.
    {
        TileFetchQueue q;
        const std::uint64_t genA = q.currentGeneration();
        const TileKey k = makeKey(20);
        TileReadyEntry e;
        e.key = k; e.generation = genA; e.w = 1; e.h = 1; e.rgba = {0};
        q.publishReady(std::move(e));
        q.bumpGeneration();
        std::vector<TileReadyEntry> out;
        q.drainReady(out);
        CHECK(out.empty(), "stale entry dropped after bumpGeneration");
        q.stop();
    }

    // (5) ready-queue overflow drops the oldest.
    {
        TileFetchQueue q;
        const std::uint64_t gen = q.currentGeneration();
        for (std::uint32_t i = 0; i < TileFetchQueue::kMaxReady + 1; ++i) {
            TileReadyEntry e;
            e.key = makeKey(100 + i);
            e.generation = gen; e.w = 1; e.h = 1; e.rgba = {0};
            q.publishReady(std::move(e));
        }
        CHECK(q.readyCount() == TileFetchQueue::kMaxReady,
              "ready queue capped at kMaxReady");
        std::vector<TileReadyEntry> out;
        q.drainReady(out);
        CHECK(out.size() == TileFetchQueue::kMaxReady, "drain returns kMaxReady");
        CHECK(out.front().key.x == 101, "oldest (x=100) was dropped");
        q.stop();
    }

    // (6) stop wakes a blocked worker; subsequent tryClaim returns
    //     false; stopped() returns true.
    {
        TileFetchQueue q;
        std::atomic<bool> claimed{false};
        std::thread worker([&] {
            TileKey outK; std::uint64_t outG = 0;
            claimed.store(q.tryClaim(outK, outG));
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(!claimed.load(), "worker still blocked");
        q.stop();
        worker.join();
        CHECK(!claimed.load(), "tryClaim returned false after stop");
        CHECK(q.stopped(), "stopped() returns true");
    }

    // (7) resetStop() clears the stop flag so the queue can be reused
    //     after Engine::shutdownGl -> initGl re-entry. Critical for
    //     HOME/resume cycles: without resetStop, the new worker spun
    //     up by TileFetchWorker::start() would immediately see
    //     tryClaim() return false and exit the loop, leaving the
    //     cache empty forever. Mirrors the assert above but verifies
    //     the opposite transition.
    {
        TileFetchQueue q;
        q.stop();
        CHECK(q.stopped(), "stopped() returns true after stop()");
        q.resetStop();
        CHECK(!q.stopped(),
              "stopped() returns false after resetStop()");
        // resetStop on an already-non-stopped queue is a no-op
        // (covered by the guard inside the implementation).
        q.resetStop();
        CHECK(!q.stopped(), "double resetStop stays cleared");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "tile_fetch_queue_test: all checks passed\n");
    return 0;
}
