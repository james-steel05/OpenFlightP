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

    // (3) visibleTiles at zoom 11 returns kMaxVisibleTiles (25) entries,
    //     all within 2^11 = 2048.
    std::array<aviation::storage::TileKey,
               aviation::geo::Camera::kMaxVisibleTiles> out;
    std::size_t n = 0;
    c.visibleTiles(out, n);
    CHECK(n == aviation::geo::Camera::kMaxVisibleTiles,
          "visible count == kMaxVisibleTiles (5x5)");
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

    // -------------------------------------------------------------------
    // Step 12 / Task 4 — worldToScreen precision refinement
    // -------------------------------------------------------------------

    // (9) worldToScreen produces a consistent east-of-centre projection at
    //     multiple zooms. The recenter-margin decision (OwnshipTracker:
    //     snap if outside [margin, W-margin]) must not flip-flop between
    //     zoom levels when the ownship holds a fixed offset from the
    //     camera. We assert the projected point lands east of viewport
    //     centre (never collapses to centre, never jumps to the wrong
    //     side) and is no further than one viewport width + recenter
    //     margin past the east edge (so the point can't have wrapped
    //     around the world — the renderer handles off-screen chevrons
    //     via the edge arrow, so a point landing just past the east
    //     edge is fine and correct).
    {
        aviation::geo::Camera zc;
        zc.lat = -26.1392; zc.lon = 28.2460;
        zc.width = 1024; zc.height = 768;
        for (double z : {9.0, 11.0, 13.0}) {
            zc.zoom = z;
            zc.headingOffsetRad = 0.0;
            double sx = 0.0, sy = 0.0;
            zc.worldToScreen(-26.1392, 28.3460, sx, sy);
            const double w = static_cast<double>(zc.width);
            const double h = static_cast<double>(zc.height);
            const double cx = w / 2.0;
            const double cy = h / 2.0;
            // East of centre: must be east of the viewport mid-line.
            CHECK(sx > cx,
                  "0.1 deg east point projects east of viewport centre");
            // And not so far east that it could have wrapped around
            // the world. One normalised world unit at this zoom is
            // (2^zoom) * width / 4 px, which is the largest a sane
            // east-offset can be; we add the renderer recenter margin
            // so the edge-arrow path is the only thing handling
            // anything past the viewport.
            const double oneWorldPx =
                static_cast<double>(1ULL << static_cast<int>(z))
                * w / 4.0;
            CHECK(sx - cx < oneWorldPx + 48.0,
                  "0.1 deg east point doesn't wrap past the east edge");
            // Vertical: must remain within 50 px of the mid-line so the
            // recenter margin (48 px) behaves predictably.
            CHECK(std::fabs(sy - cy) < 50.0,
                  "0.1 deg east point has no significant vertical offset");
        }
    }

    // (10) worldToScreen headingOffsetRad rotates about viewport centre.
    //      headingOffsetRad = ownship.headingDeg. With heading-up
    //      semantics, heading = -90 deg (west) means west points up, so
    //      an east-of-centre point lands south (larger y on screen).
    //      This is the heading-up invariant the OwnshipTracker relies on.
    {
        aviation::geo::Camera rot;
        rot.lat = -26.1392; rot.lon = 28.2460;
        rot.zoom = 11.0;
        rot.width = 1024; rot.height = 768;
        rot.headingOffsetRad = 0.0;
        double eastSx = 0.0, eastSy = 0.0;
        rot.worldToScreen(-26.1392, 28.3460, eastSx, eastSy);

        rot.headingOffsetRad = -1.5707963; // -pi/2 (heading west)
        double rotSx = 0.0, rotSy = 0.0;
        rot.worldToScreen(-26.1392, 28.3460, rotSx, rotSy);

        // Heading west: east-of-centre moves to the bottom of the screen
        // (south, larger y) because "west up" forces east down.
        CHECK(rotSy > eastSy,
              "heading west moves east-of-centre point south (larger y)");
        // A 90-deg rotation must actually move the point — guard
        // against the no-op code path.
        const double dx = rotSx - eastSx;
        const double dy = rotSy - eastSy;
        CHECK(std::sqrt(dx * dx + dy * dy) > 1.0,
              "heading west rotation visibly displaces east-of-centre point");
    }

    // (11) worldToClip honours headingOffsetRad so the tile, airspace,
    //      obstacle, and terrain renderers all rotate as a single
    //      world in heading-up mode. The contract is: with
    //      headingOffsetRad = +pi/2 (heading east), an east-of-centre
    //      world point projects to the top of the clip-space viewport
    //      (positive cy in the y-up clip frame). With -pi/2 (heading
    //      west), east-of-centre projects to the bottom. This is the
    //      inverse-but-same-direction invariant the OwnshipRenderer's
    //      heading-up mode relies on. (Test (10) above verifies the
    //      same invariant in pixel space via worldToScreen; this test
    //      pins the clip-space version that the four world overlays
    //      actually consume.)
    {
        aviation::geo::Camera hcc;
        hcc.lat = -26.1392; hcc.lon = 28.2460;
        hcc.zoom = 11.0;
        hcc.width = 1024; hcc.height = 768;

        // North-up baseline: east-of-centre world point projects to
        // positive clip-x, zero clip-y.
        hcc.headingOffsetRad = 0.0;
        double baseCx = 0.0, baseCy = 0.0;
        hcc.worldToClip(-26.1392, 28.3460, baseCx, baseCy);
        CHECK(baseCx > 0.0,
              "east-of-centre point has positive clip-x in north-up");
        CHECK(std::fabs(baseCy) < 1e-6,
              "east-of-centre point has zero clip-y in north-up");

        // Heading east (+pi/2): world rotates CCW math in y-up frame,
        // so east-of-centre moves to the top of the clip viewport
        // (positive cy).
        hcc.headingOffsetRad = 1.5707963;
        double eastCx = 0.0, eastCy = 0.0;
        hcc.worldToClip(-26.1392, 28.3460, eastCx, eastCy);
        CHECK(eastCy > 0.0,
              "heading east rotates east-of-centre to positive clip-y (top of screen)");
        CHECK(eastCx < baseCx,
              "heading east reduces east-of-centre clip-x (rotated away from east edge)");

        // Heading west (-pi/2): world rotates CW math, so east-of-
        // centre moves to the bottom of the clip viewport (negative cy).
        hcc.headingOffsetRad = -1.5707963;
        double westCx = 0.0, westCy = 0.0;
        hcc.worldToClip(-26.1392, 28.3460, westCx, westCy);
        CHECK(westCy < 0.0,
              "heading west rotates east-of-centre to negative clip-y (bottom of screen)");
        CHECK(westCx < baseCx,
              "heading west reduces east-of-centre clip-x (rotated away from east edge)");

        // Sanity: 90-deg rotations must actually move the point —
        // guards against a no-op rotation block in worldToClip.
        const double dx = eastCx - baseCx;
        const double dy = eastCy - baseCy;
        CHECK(std::sqrt(dx * dx + dy * dy) > 1e-3,
              "worldToClip visibly displaces point under 90-deg heading-up rotation");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "camera_projection_test: all checks passed\n");
    return 0;
}