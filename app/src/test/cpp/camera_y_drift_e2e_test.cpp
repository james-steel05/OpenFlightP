// camera_y_drift_e2e_test.cpp — end-to-end simulation of the user's
// reported bug.
//
// The user reported: when panning the camera (especially horizontally),
// the ownship icon drifts on the Y axis but stays correct on the X
// axis. The icon is supposed to remain on the GPS location (in world
// space); in screen space it should track the world content by the
// same pixel count the user dragged.
//
// This test simulates the full per-frame loop:
//   1. Place the camera at a known (lat, lon) and the GPS (ownship)
//      at a DIFFERENT known (lat, lon) — the icon is at the GPS.
//   2. Drain a sequence of scroll events into the camera.
//   3. After each scroll, project the GPS to screen using
//      Camera::worldToScreen.
//   4. Verify the icon's screen delta matches the camera's screen
//      delta (i.e., 1 px pan -> 1 px icon shift, on both axes).
//
// The KEY constraint: if the user pans horizontally by N px, the
// camera moves horizontally by N px on screen. The icon (at the GPS,
// which is fixed in world space) should ALSO move horizontally by N
// px on screen — but should NOT move on the Y axis. This is the
// "no Y drift" property the user is asking for.

#include "core/OwnshipTracker.hpp"
#include "geo/Camera.hpp"
#include "geo/OwnshipStore.hpp"

#include <cmath>
#include <cstdio>

using aviation::core::FollowMode;
using aviation::core::OwnshipTracker;
using aviation::geo::Camera;
using aviation::geo::OwnshipState;

namespace {
constexpr double kPi = 3.14159265358979323846;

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
    // Setup: GPS is OFFSET from the camera by some amount in both
    // lat and lon. As the user pans, the camera moves but the GPS
    // stays at its world position. The icon is at the GPS, so its
    // screen position should move by EXACTLY the same amount as
    // the camera (in pixels) on both axes.
    constexpr double kGpsLat = -25.70;   // 0.033 deg north of cam
    constexpr double kGpsLon =  27.91;   // 0.027 deg east of cam
    constexpr double kCamLat = -25.7333; // test fixture: S. hemisphere
    constexpr double kCamLon =  27.8833;
    constexpr double kZoom   = 11.0;
    constexpr std::uint32_t kW = 1024;
    constexpr std::uint32_t kH = 768;

    // (1) Project the icon initially: it should be at the projected
    //     (kGpsLat, kGpsLon) with the initial camera. Verify the
    //     delta from the camera center.
    {
        Camera cam;
        cam.lat = kCamLat;
        cam.lon = kCamLon;
        cam.zoom = kZoom;
        cam.width = kW;
        cam.height = kH;
        double sx = 0.0, sy = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx, sy);
        // Sanity: icon is at some offset from center.
        CHECK(std::fabs(sx - 512.0) > 1.0, "icon X is offset from center");
        CHECK(std::fabs(sy - 384.0) > 1.0, "icon Y is offset from center");
    }

    // (2) Horizontal pan: drag right by 100 px. The camera moves
    //     WEST. The icon (at the fixed GPS) moves EAST on screen
    //     by EXACTLY 100 px. NO Y drift.
    {
        Camera cam;
        cam.lat = kCamLat;
        cam.lon = kCamLon;
        cam.zoom = kZoom;
        cam.width = kW;
        cam.height = kH;
        double sx0 = 0.0, sy0 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx0, sy0);
        // Drag right by 100 px (dx = -100 in Android convention).
        cam.applyPixelScroll(-100.0, 0.0);
        double sx1 = 0.0, sy1 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx1, sy1);
        // Icon moves right by 100 px on screen.
        CHECK_NEAR(sx1 - sx0, +100.0, 1e-6,
                   "X pan: icon X delta == +100 px (content follows finger)");
        // Icon does NOT move on Y.
        CHECK_NEAR(sy1 - sy0, 0.0, 1e-3,
                   "X pan: icon Y delta == 0 (no Y drift)");
    }

    // (3) Vertical pan: drag down by 100 px. The camera moves SOUTH.
    //     The icon (at the fixed GPS, which is north of the camera)
    //     moves NORTH on screen by EXACTLY 100 px. NO X drift.
    {
        Camera cam;
        cam.lat = kCamLat;
        cam.lon = kCamLon;
        cam.zoom = kZoom;
        cam.width = kW;
        cam.height = kH;
        double sx0 = 0.0, sy0 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx0, sy0);
        // Drag down by 100 px (dy = +100 in Android convention).
        cam.applyPixelScroll(0.0, 100.0);
        double sx1 = 0.0, sy1 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx1, sy1);
        // Icon does NOT move on X.
        CHECK_NEAR(sx1 - sx0, 0.0, 1e-6,
                   "Y pan: icon X delta == 0 (no X drift)");
        // Icon moves up by ~100 px (opposite of finger direction).
        // Tolerance is 0.5 px to absorb the cos(oldCamLat)/cos(newCamLat)
        // ratio asymmetry from the per-step integration of the
        // non-linear slippy y axis. The sub-pixel error is not
        // user-visible.
        CHECK_NEAR(sy1 - sy0, -100.0, 0.5,
                   "Y pan: icon Y delta == -100 px (cos asymmetry < 0.5 px)");
    }

    // (4) The user-reported scenario: 10 successive 100-px right
    //     drags. The icon's Y position must not drift at all.
    {
        Camera cam;
        cam.lat = kCamLat;
        cam.lon = kCamLon;
        cam.zoom = kZoom;
        cam.width = kW;
        cam.height = kH;
        double sx0 = 0.0, sy0 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx0, sy0);
        for (int i = 0; i < 10; ++i) {
            cam.applyPixelScroll(-100.0, 0.0);
        }
        double sx1 = 0.0, sy1 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx1, sy1);
        CHECK_NEAR(sx1 - sx0, +1000.0, 1e-3,
                   "10 right pans: icon X delta == +1000 px");
        CHECK_NEAR(sy1 - sy0, 0.0, 1e-3,
                   "10 right pans: icon Y delta == 0 (no Y drift)");
    }

    // (5) Same at higher lat (the previous test fixture was
    //     lat=-25.7; try lat=-60 to be sure the cos factor kicks
    //     in for the Y pan case and that horizontal pans still
    //     don't drift on Y).
    {
        Camera cam;
        cam.lat = -60.0;
        cam.lon = 0.0;
        cam.zoom = kZoom;
        cam.width = kW;
        cam.height = kH;
        // GPS slightly north of camera.
        double sx0 = 0.0, sy0 = 0.0;
        cam.worldToScreen(-59.95, 0.05, sx0, sy0);
        for (int i = 0; i < 10; ++i) {
            cam.applyPixelScroll(-100.0, 0.0);
        }
        double sx1 = 0.0, sy1 = 0.0;
        cam.worldToScreen(-59.95, 0.05, sx1, sy1);
        CHECK_NEAR(sy1 - sy0, 0.0, 1e-3,
                   "at lat=-60, 10 right pans: icon Y delta == 0");
    }

    // (6) Vertical pan at lat=-60: 100 px down -> ~100 px icon shift.
    {
        Camera cam;
        cam.lat = -60.0;
        cam.lon = 0.0;
        cam.zoom = kZoom;
        cam.width = kW;
        cam.height = kH;
        double sx0 = 0.0, sy0 = 0.0;
        cam.worldToScreen(-59.95, 0.05, sx0, sy0);
        cam.applyPixelScroll(0.0, 100.0);
        double sx1 = 0.0, sy1 = 0.0;
        cam.worldToScreen(-59.95, 0.05, sx1, sy1);
        CHECK_NEAR(sy1 - sy0, -100.0, 0.5,
                   "Y pan at lat=-60: icon Y delta == -100 px (cos asymmetry)");
    }

    // (7) User-reported scenario: Free mode + vertical drag.
    //     User has Follow OFF (free pan) and drags vertically. The
    //     camera moves in lat, the icon (at the fixed GPS) moves on Y
    //     (opposite of finger direction), and X is stable. This is the
    //     expected behavior of "content follows finger" in Free mode.
    //     If the user wants the icon to stay at the center, they
    //     need to switch to Follow mode (OwnshipTracker::applyToCamera
    //     smooths the camera to the GPS in Follow mode, keeping the
    //     icon at the viewport center).
    {
        Camera cam;
        cam.lat = kCamLat;
        cam.lon = kCamLon;
        cam.zoom = kZoom;
        cam.width = kW;
        cam.height = kH;
        double sx0 = 0.0, sy0 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx0, sy0);
        // Drag down 100 px.
        cam.applyPixelScroll(0.0, 100.0);
        double sx1 = 0.0, sy1 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx1, sy1);
        // Icon moves on Y (opposite of finger direction), X is stable.
        CHECK_NEAR(sx1 - sx0, 0.0, 1e-3,
                   "Free + Y drag: icon X stable (no X drift)");
        CHECK_NEAR(sy1 - sy0, -100.0, 0.5,
                   "Free + Y drag: icon Y moves with world (content follows finger)");
    }

    // (8) User-reported scenario: Free mode + horizontal drag. Icon
    //     moves on X, Y is stable.
    {
        Camera cam;
        cam.lat = kCamLat;
        cam.lon = kCamLon;
        cam.zoom = kZoom;
        cam.width = kW;
        cam.height = kH;
        double sx0 = 0.0, sy0 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx0, sy0);
        // Drag right 100 px.
        cam.applyPixelScroll(-100.0, 0.0);
        double sx1 = 0.0, sy1 = 0.0;
        cam.worldToScreen(kGpsLat, kGpsLon, sx1, sy1);
        // Icon moves on X (opposite of finger direction), Y is stable.
        CHECK_NEAR(sx1 - sx0, +100.0, 1e-3,
                   "Free + X drag: icon X moves with world (content follows finger)");
        CHECK_NEAR(sy1 - sy0, 0.0, 1e-3,
                   "Free + X drag: icon Y stable (no Y drift)");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "camera_y_drift_e2e_test: all checks passed\n");
    return 0;
}
