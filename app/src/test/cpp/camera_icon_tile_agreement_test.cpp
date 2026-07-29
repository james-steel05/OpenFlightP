// camera_icon_tile_agreement_test.cpp — host-side verification that
// the ownship icon (drawn via Camera::worldToScreen) lands at the
// SAME screen position as the world content (tiles, drawn via clip
// space) for the SAME world point.
//
// Why this matters: the user reported "the icon drifts off the GPS
// on the map when I pan the camera, only on the Y axis and not the X
// axis". The root cause was an inconsistency between the icon's
// pixel projection and the tile renderer's clip-space projection:
// the icon used `scale * width / 4` for BOTH X and Y px-per-world-unit
// (because px-per-world-unit was a single number, sized to the width),
// but the tile renderer uses `scale * height / 4` for Y (because the
// viewport maps clip space to pixels with `width/2` for X and
// `height/2` for Y, and the tiles project to clip space at
// `scale/2` per world unit).
//
// For a SQUARE viewport (width == height) the two formulas happen
// to agree, so the bug is invisible. For any non-square viewport
// (landscape phones, tablets, anything but 1:1) the icon and the
// world disagree on Y, and the disagreement grows linearly with
// panning. That is what the user saw.
//
// This test:
//   1. Sets up a non-square viewport (1024 x 768).
//   2. Projects the GPS (lat, lon) through Camera::worldToScreen
//      (the icon's path).
//   3. Projects the GPS (lat, lon) through Camera::worldToClip then
//      the standard viewport transform (the tile's path).
//   4. Verifies the two pixel positions agree to sub-pixel accuracy
//      for both X and Y. Pre-fix, the Y disagrees by a factor of
//      (width - height) / 4 — i.e., for 1024x768 at zoom 11 the
//      GPS would be projected ~19 px above where the tiles put it,
//      and that gap widens as the user pans.
//   5. Repeats after a 100 px vertical pan to make sure the icon
//      and the world still agree (the bug also caused the icon to
//      "outrun" the world during pans).
//   6. Repeats at lat=-60 to cover the cos(L) factor.
//
// The companion test camera_apply_pixel_scroll_test.cpp checks
// the CAMERA-state math; this test checks the SCREEN-PROJECTION
// agreement between the two renderers. They are independent
// invariants — fixing one without the other is what allowed the
// Y-only drift to slip through the test suite last time.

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
            std::fprintf(stderr, "FAIL: %s (line %d) %f vs %f (diff %f, eps %f)\n", \
                msg, __LINE__, (double)(a), (double)(b), \
                std::fabs((a) - (b)), (double)(eps)); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

// Project a (lat, lon) through the tile renderer's clip-space path:
//   clip_x = (wx - camWx) * scale/2
//   clip_y = -(wy - camWy) * scale/2
//   pixel_x = (clip_x + 1) * width / 2
//   pixel_y = (1 - clip_y) * height / 2
static void tileProjectPixel(const Camera& cam, double lat, double lon,
                             double& outSx, double& outSy) {
    const int zi = static_cast<int>(std::floor(cam.zoom + 1e-9));
    const double scale = static_cast<double>(1ULL << zi);
    const double kClipPerWorldUnit = scale / 2.0;
    double wx = 0.0, wy = 0.0;
    double camWx = 0.0, camWy = 0.0;
    cam.worldCoords(lat, lon, wx, wy);
    cam.worldCoords(cam.lat, cam.lon, camWx, camWy);
    const double cx = (wx - camWx) * kClipPerWorldUnit;
    const double cy = -(wy - camWy) * kClipPerWorldUnit;
    outSx = (cx + 1.0) * static_cast<double>(cam.width)  / 2.0;
    outSy = (1.0 - cy) * static_cast<double>(cam.height) / 2.0;
}

// Returns the per-pixel difference between the icon's worldToScreen
// and the tile's clip-space projection for the same world point. A
// non-zero diff means the icon and the world disagree.
static void diffIconVsTile(const Camera& cam, double lat, double lon,
                           double& outDx, double& outDy) {
    double ix = 0.0, iy = 0.0;
    double tx = 0.0, ty = 0.0;
    cam.worldToScreen(lat, lon, ix, iy);
    tileProjectPixel(cam, lat, lon, tx, ty);
    outDx = ix - tx;
    outDy = iy - ty;
}

int main() {
    constexpr double kGpsLat = -25.70;
    constexpr double kGpsLon =  27.91;
    constexpr double kCamLat = -25.7333;
    constexpr double kCamLon =  27.8833;
    constexpr double kZoom   = 11.0;

    // -----------------------------------------------------------------
    // (1) Non-square viewport (1024x768). The icon and the tile MUST
    //     project the same world point to the same screen pixel.
    //     This is the heart of the fix.
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  = 1024;
        cam.height =  768;
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, kGpsLat, kGpsLon, dx, dy);
        // Allow 1e-6 px sub-pixel error from the double-roundtrip.
        CHECK_NEAR(dx, 0.0, 1e-6,
                   "1024x768: icon X == tile X for same world point");
        CHECK_NEAR(dy, 0.0, 1e-6,
                   "1024x768: icon Y == tile Y for same world point (Y-only-drift fix)");
    }

    // -----------------------------------------------------------------
    // (2) Portrait viewport (768x1024). Same check, opposite aspect.
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  =  768;
        cam.height = 1024;
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, kGpsLat, kGpsLon, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6,
                   "768x1024: icon X == tile X");
        CHECK_NEAR(dy, 0.0, 1e-6,
                   "768x1024: icon Y == tile Y");
    }

    // -----------------------------------------------------------------
    // (3) Phone landscape (2160x1080). Modern phone in landscape.
    //     This is the case the user actually has.
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  = 2160;
        cam.height = 1080;
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, kGpsLat, kGpsLon, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6,
                   "2160x1080: icon X == tile X");
        CHECK_NEAR(dy, 0.0, 1e-6,
                   "2160x1080: icon Y == tile Y (the user's viewport)");
    }

    // -----------------------------------------------------------------
    // (4) Phone portrait (1080x2160).
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  = 1080;
        cam.height = 2160;
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, kGpsLat, kGpsLon, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6,
                   "1080x2160: icon X == tile X");
        CHECK_NEAR(dy, 0.0, 1e-6,
                   "1080x2160: icon Y == tile Y");
    }

    // -----------------------------------------------------------------
    // (5) Square viewport (1024x1024). The two formulas happen to
    //     agree on a square viewport, so this case passes both
    //     pre-fix and post-fix — included as a regression check
    //     for the case that DOES work.
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  = 1024;
        cam.height = 1024;
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, kGpsLat, kGpsLon, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6, "1024x1024: icon X == tile X");
        CHECK_NEAR(dy, 0.0, 1e-6, "1024x1024: icon Y == tile Y");
    }

    // -----------------------------------------------------------------
    // (6) After a 100 px Y pan, the icon and the tile must STILL
    //     agree on Y. This is the actual user-reported scenario:
    //     the icon and the world diverge as the user pans.
    //     Pre-fix: after one 100 px pan, the icon Y was off from
    //     the tile Y by 19 px (1024x768) and grew with each pan.
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  = 1024;
        cam.height =  768;
        cam.applyPixelScroll(0.0, 100.0);
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, kGpsLat, kGpsLon, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6, "after 100 px Y pan: icon X == tile X");
        CHECK_NEAR(dy, 0.0, 1e-6, "after 100 px Y pan: icon Y == tile Y (no drift)");
    }

    // -----------------------------------------------------------------
    // (7) After a sequence of 10 vertical pans, the icon and the
    //     tile must STILL agree. The user reported the drift
    //     accumulating as they pan, so this is the smoking gun.
    //     Pre-fix: at 1024x768, the icon-tile Y gap grew to
    //     ~190 px after 10 pans (19 px per 100 px pan * 10).
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  = 1024;
        cam.height =  768;
        for (int i = 0; i < 10; ++i) cam.applyPixelScroll(0.0, 100.0);
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, kGpsLat, kGpsLon, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6, "after 10x100 px Y pans: icon X == tile X");
        CHECK_NEAR(dy, 0.0, 1e-6, "after 10x100 px Y pans: icon Y == tile Y (no accumulation)");
    }

    // -----------------------------------------------------------------
    // (8) High-latitude case (lat=-60). The cos(L) factor magnifies
    //     the disagreement by 1/cos(60) = 2x compared to the equator.
    //     Pre-fix: at lat=-60, 1024x768, after one 100 px pan the
    //     gap was ~38 px and grew to ~380 px after 10 pans.
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = -60.0;
        cam.lon  =   0.0;
        cam.zoom = kZoom;
        cam.width  = 1024;
        cam.height =  768;
        // Place the GPS slightly north of the camera.
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, -59.95, 0.05, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6, "lat=-60, static: icon X == tile X");
        CHECK_NEAR(dy, 0.0, 1e-6, "lat=-60, static: icon Y == tile Y");
        for (int i = 0; i < 10; ++i) cam.applyPixelScroll(0.0, 100.0);
        diffIconVsTile(cam, -59.95, 0.05, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6, "lat=-60, 10 Y pans: icon X == tile X");
        CHECK_NEAR(dy, 0.0, 1e-6, "lat=-60, 10 Y pans: icon Y == tile Y");
    }

    // -----------------------------------------------------------------
    // (9) The X axis must remain consistent (it was already correct,
    //     but the fix touches applyPixelScroll which both X and Y
    //     share — guard against regressing the X path).
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  = 1024;
        cam.height =  768;
        for (int i = 0; i < 10; ++i) cam.applyPixelScroll(-100.0, 0.0);
        double dx = 0.0, dy = 0.0;
        diffIconVsTile(cam, kGpsLat, kGpsLon, dx, dy);
        CHECK_NEAR(dx, 0.0, 1e-6, "10 X pans: icon X == tile X (regression guard)");
        CHECK_NEAR(dy, 0.0, 1e-6, "10 X pans: icon Y == tile Y (regression guard)");
    }

    // -----------------------------------------------------------------
    // (10) Sanity: the icon should still land on the camera (i.e.
    //      the camera at the center of the viewport) when the
    //      projection is queried at the camera itself. (This is
    //      the trivial identity — the camera always projects to
    //      the viewport center.)
    // -----------------------------------------------------------------
    {
        Camera cam;
        cam.lat  = kCamLat;
        cam.lon  = kCamLon;
        cam.zoom = kZoom;
        cam.width  = 1024;
        cam.height =  768;
        double ix = 0.0, iy = 0.0;
        cam.worldToScreen(cam.lat, cam.lon, ix, iy);
        CHECK_NEAR(ix, 512.0, 1e-6, "camera X projects to viewport center");
        CHECK_NEAR(iy, 384.0, 1e-6, "camera Y projects to viewport center");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "camera_icon_tile_agreement_test: all checks passed\n");
    return 0;
}
