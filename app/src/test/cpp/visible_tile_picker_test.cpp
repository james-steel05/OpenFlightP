// visible_tile_picker_test.cpp — host-side verification of TileRenderer's
// visible-tile picker path.
//
// Two checks:
//   (1) drawFrame on host returns false without crashing (no real GL).
//   (2) The visible-tile picker produces 4..16 keys at zoom 11, all at
//       z=11.

#include <array>
#include <cstdio>
#include <vector>

#include "geo/Camera.hpp"
#include "geo/TileCache.hpp"
#include "geo/TileRenderer.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::Camera;
using aviation::geo::TileCache;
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

    // Wire a cache with a no-op loader.
    TileCache cache([](const TileKey&, std::vector<std::uint8_t>&,
                       std::uint32_t& w, std::uint32_t& h) {
        w = 1;
        h = 1;
        return true;
    });
    TileRenderer r;
    r.attach(&cache);

    // (1) drawFrame on host returns false (no real GL) but does not crash.
    CHECK(!r.drawFrame(c), "drawFrame on host returns false");

    // (2) The visible-tile picker produces 4..16 keys for the camera.
    std::array<TileKey, 16> out;
    std::size_t n = 0;
    c.visibleTiles(out, n);
    CHECK(n >= 4 && n <= 16, "visible count 4..16");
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