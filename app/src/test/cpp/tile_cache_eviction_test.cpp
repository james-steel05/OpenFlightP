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

// File-scope counter for the deleter callback. Function pointer
// (matches TileCache::TextureDeleter) — not a capturing lambda.
int g_deleteCount = 0;
void trackDelete(std::uint32_t /*t*/) { ++g_deleteCount; }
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

    // (4) LRU insertOrReplace contract: replacing an existing key
    // must free the old texture handle, not leak it. We track
    // deletions via a counter callback to verify.
    g_deleteCount = 0;
    for (int i = 0; i < 10; ++i) {
        cache.insertOrReplace(
            TileKey{11, static_cast<std::uint32_t>(i), 0},
            /*tex=*/static_cast<std::uint32_t>(1000 + i), &trackDelete);
    }
    CHECK(cache.size() == 10, "10 distinct inserts -> size 10");
    CHECK(g_deleteCount == 0, "no deletions yet (under cap)");

    // Re-insert key 5 with a new texture handle. The OLD handle for
    // key 5 must be freed (no leak) and size must stay 10.
    cache.insertOrReplace(TileKey{11, 5, 0}, 9999, &trackDelete);
    CHECK(cache.size() == 10, "replace keeps size 10");
    CHECK(g_deleteCount == 1, "old handle was freed on replace");

    // Re-insert the same key 5 again. The handle we just installed
    // (9999) must be freed.
    cache.insertOrReplace(TileKey{11, 5, 0}, 7777, &trackDelete);
    CHECK(cache.size() == 10, "second replace keeps size 10");
    CHECK(g_deleteCount == 2, "second replace freed the first replace's handle");

    // (5) Eviction at the cap. Insert kMaxCachedTiles + 5 distinct
    // keys and verify the tail is evicted (oldest first).
    g_deleteCount = 0;
    cache.clear();
    for (int i = 0; i < static_cast<int>(TileCache::kMaxCachedTiles); ++i) {
        cache.insertOrReplace(
            TileKey{12, static_cast<std::uint32_t>(i), 0},
            static_cast<std::uint32_t>(2000 + i), &trackDelete);
    }
    CHECK(cache.size() == TileCache::kMaxCachedTiles, "at cap");
    CHECK(g_deleteCount == 0, "no eviction yet");
    // Push 5 more (different x's so they don't collide with existing).
    for (int i = 0; i < 5; ++i) {
        cache.insertOrReplace(
            TileKey{12, static_cast<std::uint32_t>(1000 + i), 0},
            static_cast<std::uint32_t>(3000 + i), &trackDelete);
    }
    CHECK(cache.size() == TileCache::kMaxCachedTiles, "still at cap after overflow");
    CHECK(g_deleteCount == 5, "5 oldest entries evicted");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "tile_cache_eviction_test: all checks passed\n");
    return 0;
}
