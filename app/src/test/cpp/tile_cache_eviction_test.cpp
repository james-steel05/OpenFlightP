// tile_cache_eviction_test.cpp — host-side verification of TileCache LRU.
//
// Step 13 — TileCache is now driven by a TileFetchQueue + worker
// instead of a synchronous Loader callback. On the host build:
//   - `textureHandle()` on miss returns 0 and does NOT enqueue
//     (the enqueue call is gated by !AVIATION_HOST_BUILD because the
//     host build has no worker to drain the queue).
//   - `flushReady()` is a no-op (it's a GL upload path).
//   - The queue still does its job — dedupe, generation drop, FIFO —
//     and is exercised by `tile_fetch_queue_test.cpp`.
//
// So on the host we can only verify the cache-miss contract:
// `textureHandle()` on a miss returns 0. The actual LRU + eviction
// logic is exercised on-device via the visible-tile draw path.

#include <cstdio>
#include <vector>

#include "geo/PngDecoder.hpp"
#include "geo/TileCache.hpp"
#include "geo/TileFetchQueue.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::PngDecoder;
using aviation::geo::TileCache;
using aviation::geo::TileFetchQueue;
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
} // namespace

int main() {
    TileFetchQueue queue;
    PngDecoder     decoder;
    TileCache      cache(&queue, &decoder);

    // (1) 64 cache misses all return 0 (host: no GL, no enqueue).
    for (int i = 0; i < 64; ++i) {
        const std::uint32_t h = cache.textureHandle(
            TileKey{11, static_cast<std::uint32_t>(i), 0});
        CHECK(h == 0, "miss returns 0");
    }
    CHECK(cache.size() == 0, "host cache stays empty (no flushReady)");

    // (2) Re-request still returns 0 (no upload path on host).
    cache.textureHandle(TileKey{11, 0, 0});
    CHECK(cache.size() == 0, "host cache still empty on re-request");

    // (3) flushReady on host is a no-op.
    cache.flushReady();
    CHECK(cache.size() == 0, "host flushReady does not change size");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "tile_cache_eviction_test: all checks passed\n");
    return 0;
}
