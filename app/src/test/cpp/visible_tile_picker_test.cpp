// visible_tile_picker_test.cpp — host-side verification of TileRenderer's
// visible-tile picker path.
//
// Two checks:
//   (1) drawFrame on host returns false without crashing (no real GL).
//   (2) The visible-tile picker produces 25 keys (5x5) at zoom 11, all
//       at z=11.

#include <array>
#include <cstdio>
#include <vector>

#include "geo/Camera.hpp"
#include "geo/PngDecoder.hpp"
#include "geo/TileCache.hpp"
#include "geo/TileFetchQueue.hpp"
#include "geo/TileRenderer.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::Camera;
using aviation::geo::PngDecoder;
using aviation::geo::TileCache;
using aviation::geo::TileFetchQueue;
using aviation::geo::TileRenderer;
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
    Camera c;
    c.lat = -26.1392;
    c.lon = 28.2460;
    c.zoom = 11.0;
    c.width = 1024;
    c.height = 768;

    // Step 13 — wire a cache against a queue + decoder. On host
    // there's no worker, so the cache's enqueue calls are no-ops
    // from the renderer's point of view (textureHandle returns 0).
    TileFetchQueue queue;
    PngDecoder     decoder;
    TileCache      cache(&queue, &decoder);
    TileRenderer r;
    r.attach(&cache);

    // (1) drawFrame on host returns false (no real GL) but does not crash.
    CHECK(!r.drawFrame(c), "drawFrame on host returns false");

    // (2) The visible-tile picker produces 4..16 keys for the camera.
    std::array<TileKey, aviation::geo::Camera::kMaxVisibleTiles> out;
    std::size_t n = 0;
    c.visibleTiles(out, n);
    CHECK(n == aviation::geo::Camera::kMaxVisibleTiles,
          "visible count == kMaxVisibleTiles (5x5)");
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(out[i].z == 11, "zoom 11");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "visible_tile_picker_test: all checks passed\n");
    return 0;
}