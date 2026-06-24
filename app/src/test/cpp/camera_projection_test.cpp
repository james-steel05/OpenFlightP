// camera_projection_test.cpp — host-side verification of Camera math.
// Exercises worldCoords / latLon roundtrip and visibleTiles bounds.

#include <array>
#include <cmath>
#include <cstdio>

#include "geo/Camera.hpp"
#include "geometry/WebMercator.hpp"

using aviation::geo::Camera;
using aviation::geometry::Mercator;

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

    // (1) Camera center projects to the actual slippy-map position of FAGC at z=11.
    double wx, wy;
    c.worldCoords(c.lat, c.lon, wx, wy);
    // Pre-computed via standard slippy math: (lat=-26.1392, lon=28.2460) at z=11
    // projects to approximately (0.5785, 0.5753). Verifying exact eps=1e-4.
    CHECK(std::fabs(wx - 0.5785) < 1e-4, "center x is 0.5785");
    CHECK(std::fabs(wy - 0.5753) < 1e-4, "center y is 0.5753");

    // (2) Inverse roundtrip.
    double lat, lon;
    c.latLon(wx, wy, lat, lon);
    CHECK(std::fabs(lat - c.lat) < 1e-9, "inverse lat");
    CHECK(std::fabs(lon - c.lon) < 1e-9, "inverse lon");

    // (3) visibleTiles at zoom 11 returns 4..16 entries, all within
    //     2^11 = 2048.
    std::array<aviation::storage::TileKey, 16> out;
    std::size_t n = 0;
    c.visibleTiles(out, n);
    CHECK(n >= 4 && n <= 16, "visible count 4..16");
    for (std::size_t i = 0; i < n; ++i) {
        const auto& k = out[i];
        CHECK(k.z == 11, "zoom 11");
        CHECK(k.x < 2048 && k.y < 2048, "tile coords in range");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "camera_projection_test: all checks passed\n");
    return 0;
}