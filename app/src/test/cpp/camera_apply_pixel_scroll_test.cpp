// camera_apply_pixel_scroll_test.cpp — host-side verification of
// Camera::applyPixelScroll.
//
// Verifies the fix for the Y-axis drift bug: the previous scroll
// handler (native-lib.cpp) computed `dLat = dy * 360 / worldPx`,
// which is the EQUATORIAL pixel-to-degree conversion. Because the
// slippy-y axis is Mercator, this is wrong at every latitude other
// than the equator. At lat=-25.7333 (a project test fixture at
// Southern-Hemisphere mid-latitude) the conversion overshoots by
// 1/cos(25.7) = 1.11x, so a
// 100 px vertical pan moves the camera ~11 px further than the user
// expects and the ownship icon (drawn at the projected GPS) appears
// to drift on the Y axis as the camera moves.
//
// Camera::applyPixelScroll fixes this by multiplying the Y magnitude
// by cos(cameraLat), so 1 px of screen movement maps to the correct
// number of degrees of lat at any latitude.

#include "geo/Camera.hpp"

#include <cmath>
#include <cstdio>

using aviation::geo::Camera;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

#define CHECK_NEAR(a, b, eps, msg) \
    do { \
        if (std::fabs((a) - (b)) > (eps)) { \
            std::fprintf(stderr, "FAIL: %s (line %d) %f vs %f\n", \
                msg, __LINE__, (double)(a), (double)(b)); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

int main() {
    constexpr double kPi = 3.14159265358979323846;

    // (1) X (lon) scroll: 100 px horizontal at zoom 11, width 1024.
    //     lon is linear in slippy-x: dLon = dxPx * 360 / pxPerSlippyUnit.
    //     pxPerSlippyUnit = scale * width / 4 = 2048 * 1024 / 4 = 524288.
    //     dLon = 100 * 360 / 524288 = 0.0687 deg.
    {
        Camera cam;
        cam.lat  = -25.7333;   // test fixture: S. hemisphere mid-lat
        cam.lon  =  27.8833;
        cam.zoom = 11.0;
        cam.width  = 1024;
        cam.height = 768;
        const double beforeLon = cam.lon;
        // 100 px right drag -> Android distanceX = e1.x - e2.x = -100.
        cam.applyPixelScroll(-100.0, 0.0);
        // Content-follows-finger: right drag -> cam moves WEST -> lon decreases.
        const double expectedDelta = 100.0 * 360.0 / 524288.0;
        CHECK_NEAR(cam.lon - beforeLon, -expectedDelta, 1e-9,
                   "100 px right drag: lon decreases by 360*100/524288 deg");
        // Lat unchanged.
        CHECK_NEAR(cam.lat, -25.7333, 1e-9, "horizontal scroll leaves lat unchanged");
    }

    // (2) Y (lat) scroll: 100 px vertical at zoom 11, lat=-25.7333.
    //     The Y px-per-world-unit uses height (NOT width) so the
    //     camera delta matches the tile renderer's Y projection on a
    //     non-square viewport (the "Y-only-drift" fix). For 1024x768
    //     at zoom 11: pxPerSlippyUnitY = scale * height / 4 = 393216.
    //     With the Mercator cos factor: dLat = dyPx * 360 * cos / pxPerSlippyUnitY
    //     = 100 * 360 * 0.901 / 393216 = 0.0825 deg.
    {
        Camera cam;
        cam.lat  = -25.7333;
        cam.lon  =  27.8833;
        cam.zoom = 11.0;
        cam.width  = 1024;
        cam.height = 768;
        const double beforeLat = cam.lat;
        // 100 px down drag (positive dy).
        cam.applyPixelScroll(0.0, 100.0);
        const double pxPerSlippyUnitY =
            2048.0 * 768.0 / 4.0; // = 393216
        const double expectedDelta = 100.0 * 360.0 * 0.901 / pxPerSlippyUnitY;
        CHECK_NEAR(cam.lat - beforeLat, -expectedDelta, 1e-3,
                   "100 px down drag: lat decreases by 360*100*cos(lat)/pxPerSlippyUnitY (height-based)");
        // Lon unchanged.
        CHECK_NEAR(cam.lon, 27.8833, 1e-9, "vertical scroll leaves lon unchanged");
    }

    // (3) Y at the equator: cos(0) = 1, so dLat = dyPx * 360 / pxPerSlippyUnitY
    //     (no compression correction needed; height-based factor).
    {
        Camera cam;
        cam.lat  = 0.0;
        cam.lon  = 0.0;
        cam.zoom = 11.0;
        cam.width  = 1024;
        cam.height = 768;
        const double beforeLat = cam.lat;
        cam.applyPixelScroll(0.0, 100.0);
        const double pxPerSlippyUnitY = 2048.0 * 768.0 / 4.0;
        const double expectedDelta = 100.0 * 360.0 / pxPerSlippyUnitY;
        CHECK_NEAR(cam.lat - beforeLat, -expectedDelta, 1e-9,
                   "100 px down drag at equator: lat decreases by 360*100/pxPerSlippyUnitY");
    }

    // (4) Y at a high latitude (e.g. -60): cos(60) = 0.5, so the
    //     correction is 2x (Mercator compression). Without the
    //     height-based factor, the camera would have moved the
    //     WRONG amount on a non-square viewport and the icon would
    //     have drifted off the GPS on the map.
    {
        Camera cam;
        cam.lat  = -60.0;
        cam.lon  = 0.0;
        cam.zoom = 11.0;
        cam.width  = 1024;
        cam.height = 768;
        const double beforeLat = cam.lat;
        cam.applyPixelScroll(0.0, 100.0);
        const double pxPerSlippyUnitY = 2048.0 * 768.0 / 4.0;
        const double expectedDelta = 100.0 * 360.0 * 0.5 / pxPerSlippyUnitY;
        CHECK_NEAR(cam.lat - beforeLat, -expectedDelta, 1e-3,
                   "100 px down drag at lat=-60: lat decreases by 2x-compressed factor (height-based)");
    }

    // (5) Round-trip: scroll by (dx, dy), then scroll by (-dx, -dy) at
    //     the NEW camera position. With the Mercator correction, the
    //     round-trip is not exact (cos changes with lat), but the
    //     residual is small for small scrolls. We just check the camera
    //     returns to within 0.001 deg of the original after a 10 px
    //     round-trip.
    {
        Camera cam;
        cam.lat  = -25.7333;
        cam.lon  =  27.8833;
        cam.zoom = 11.0;
        cam.width  = 1024;
        cam.height = 768;
        const double beforeLat = cam.lat;
        const double beforeLon = cam.lon;
        cam.applyPixelScroll(-50.0, 50.0);  // small scroll
        cam.applyPixelScroll( 50.0, -50.0); // undo
        CHECK_NEAR(cam.lat, beforeLat, 1e-3, "round-trip scroll: lat returns");
        CHECK_NEAR(cam.lon, beforeLon, 1e-3, "round-trip scroll: lon returns");
    }

    // (6) The world->screen round-trip after a scroll: the camera
    //     center must still project to the viewport center (the
    //     camera always projects to center, by definition), AND the
    //     world point that was at the original camera center must now
    //     appear 100 px DOWN on screen (because the user dragged the
    //     camera 100 px north, the original center content scrolls
    //     DOWN by 100 px).
    {
        Camera cam;
        cam.lat  = -25.7333;
        cam.lon  =  27.8833;
        cam.zoom = 11.0;
        cam.width  = 1024;
        cam.height = 768;
        const double origLat = cam.lat;
        const double origLon = cam.lon;
        const double cx = 1024.0 / 2.0;
        const double cy = 768.0 / 2.0;

        // 100 px DOWN drag -> camera moves north (lat increases).
        cam.applyPixelScroll(0.0, 100.0);

        // Camera center still projects to viewport center.
        double sxn = 0.0, syn = 0.0;
        cam.worldToScreen(cam.lat, cam.lon, sxn, syn);
        CHECK_NEAR(sxn, cx, 1e-6, "post-scroll camera center sx == cx");
        CHECK_NEAR(syn, cy, 1e-6, "post-scroll camera center sy == cy");

        // The original camera center, projected after the scroll, must
        // be ~100 px ABOVE the viewport center (the content that was
        // at center is now further up because the camera moved north).
        // "Above" in pixel space (y-down) means smaller sy.
        double sxo = 0.0, syo = 0.0;
        cam.worldToScreen(origLat, origLon, sxo, syo);
        CHECK_NEAR(sxo, cx, 1e-6, "original point sx still near cx");
        // Allow 1 px slack for the cos(lat) approximation; the
        // residual at lat=-25.7 is on the order of 1e-4 deg = 0.1 px.
        CHECK_NEAR(syo, cy - 100.0, 1.0,
                   "original point sy shifted by ~100 px (round-trip accuracy)");
    }

    // (7) Zero-width camera: applyPixelScroll is a no-op (camera not
    //     yet sized). The JNI binding may issue a scroll before the
    //     GL surface dimensions are known; without this guard, a div-
    //     by-zero would slip through.
    {
        Camera cam;
        cam.lat  = -25.7333;
        cam.lon  =  27.8833;
        cam.zoom = 11.0;
        cam.width = 0;
        cam.height = 0;
        cam.applyPixelScroll(100.0, 100.0);
        CHECK_NEAR(cam.lat, -25.7333, 1e-9, "zero-width scroll: lat unchanged");
        CHECK_NEAR(cam.lon,  27.8833, 1e-9, "zero-width scroll: lon unchanged");
    }

    // (8) Lat clamp: scrolling past the pole clamps lat to +/- 85.
    {
        Camera cam;
        cam.lat  = 84.0;
        cam.lon  = 0.0;
        cam.zoom = 11.0;
        cam.width  = 1024;
        cam.height = 768;
        // Large negative dy -> large positive dLat (camera moves north).
        cam.applyPixelScroll(0.0, -1e6);
        CHECK(cam.lat <=  85.0 + 1e-9, "lat clamped to <= 85");
        CHECK(cam.lat >= -85.0 - 1e-9, "lat clamped to >= -85");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "camera_apply_pixel_scroll_test: all checks passed\n");
    return 0;
}
