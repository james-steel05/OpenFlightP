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

    // -------------------------------------------------------------------
    // Step 12 / Task 3 — headingOffsetRad + worldToScreen
    // -------------------------------------------------------------------

    // (4) headingOffsetRad defaults to 0 on a freshly constructed Camera.
    {
        aviation::geo::Camera fresh;
        CHECK(fresh.headingOffsetRad == 0.0, "headingOffsetRad defaults to 0");
    }

    // (5) setHeadingOffsetDeg converts degrees -> radians.
    {
        aviation::geo::Camera hd;
        hd.setHeadingOffsetDeg(90.0);
        CHECK(std::fabs(hd.headingOffsetRad - 1.5707963) < 1e-3,
              "setHeadingOffsetDeg(90) -> pi/2");
        hd.setHeadingOffsetDeg(180.0);
        CHECK(std::fabs(hd.headingOffsetRad - 3.1415926) < 1e-3,
              "setHeadingOffsetDeg(180) -> pi");
        hd.setHeadingOffsetDeg(0.0);
        CHECK(hd.headingOffsetRad == 0.0,
              "setHeadingOffsetDeg(0) -> 0");
    }

    // (6) worldToScreen is identity-projection at the camera center
    //     (projects to roughly the viewport centre, within 10 px).
    {
        aviation::geo::Camera cc;
        cc.lat = -26.1392; cc.lon = 28.2460;
        cc.zoom = 11.0;
        cc.width = 1024; cc.height = 768;
        cc.headingOffsetRad = 0.0;
        double sx = -1.0, sy = -1.0;
        cc.worldToScreen(cc.lat, cc.lon, sx, sy);
        CHECK(std::fabs(sx - 512.0) < 10.0, "sx ~ viewport centre");
        CHECK(std::fabs(sy - 384.0) < 10.0, "sy ~ viewport centre");
    }

    // (7) worldToScreen lands outside [0, W] x [0, H] when far from centre
    //     (5 deg lat offset is well beyond any 1024x768 viewport at zoom 11).
    {
        aviation::geo::Camera far;
        far.lat = -26.1392; far.lon = 28.2460;
        far.zoom = 11.0;
        far.width = 1024; far.height = 768;
        far.headingOffsetRad = 0.0;
        double sx = 0.0, sy = 0.0;
        far.worldToScreen(-31.1392, 28.2460, sx, sy);
        const bool outside =
            sx < 0.0 || sx > 1024.0 || sy < 0.0 || sy > 768.0;
        CHECK(outside, "worldToScreen far point is outside viewport");
    }

    // (8) worldToScreen respects headingOffsetRad (rotation).
    //     A 90-deg rotation must visibly shift the projected pixel.
    {
        aviation::geo::Camera rot;
        rot.lat = -26.1392; rot.lon = 28.2460;
        rot.zoom = 11.0;
        rot.width = 1024; rot.height = 768;
        rot.headingOffsetRad = 0.0;
        double sx0 = 0.0, sy0 = 0.0;
        rot.worldToScreen(-26.20, 28.30, sx0, sy0);

        rot.headingOffsetRad = 1.5707963; // ~pi/2
        double sx90 = 0.0, sy90 = 0.0;
        rot.worldToScreen(-26.20, 28.30, sx90, sy90);

        const double dx = sx90 - sx0;
        const double dy = sy90 - sy0;
        CHECK(std::sqrt(dx * dx + dy * dy) > 1.0,
              "worldToScreen position moved under 90-deg rotation");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "camera_projection_test: all checks passed\n");
    return 0;
}