// tile_cache_eviction_test.cpp — host-side verification of TileCache LRU.
//
// Exercises the three properties the brief calls out:
//   (1) 64 inserts keep all 64, loader called 64 times.
//   (2) Re-request hits the cache; loader not called again.
//   (3) 65th insert evicts the oldest; size stays at 64.

#include <cstdio>
#include <vector>

#include "geo/TileCache.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::TileCache;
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

// Returns true with a 1x1 white pixel on every call; counts invocations.
struct CountingLoader {
    int calls = 0;
    bool operator()(const TileKey&, std::vector<std::uint8_t>& r,
                    std::uint32_t& w, std::uint32_t& h) {
        ++calls;
        r = {255, 255, 255, 255};
        w = 1;
        h = 1;
        return true;
    }
};
} // namespace

int main() {
    CountingLoader cl;
    TileCache cache([&](const TileKey& k, std::vector<std::uint8_t>& r,
                        std::uint32_t& w, std::uint32_t& h) {
        return cl(k, r, w, h);
    });

    // (1) Insert 64 tiles — all stay, loader called 64 times.
    for (int i = 0; i < 64; ++i) {
        cache.textureHandle(TileKey{11, static_cast<std::uint32_t>(i), 0});
    }
    CHECK(cl.calls == 64, "loader called 64 times");
    CHECK(cache.size() == 64, "cache size 64");

    // (2) Re-request an existing tile — loader NOT called again.
    cache.textureHandle(TileKey{11, 0, 0});
    CHECK(cl.calls == 64, "loader not called on hit");

    // (3) Insert 65th tile — oldest evicted, size stays 64, loader 65.
    cache.textureHandle(TileKey{11, 64, 0});
    CHECK(cl.calls == 65, "loader called for 65th tile");
    CHECK(cache.size() == 64, "cache size still 64 (LRU evicted)");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "tile_cache_eviction_test: all checks passed\n");
    return 0;
}
