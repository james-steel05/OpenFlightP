// ownship_tracker_recenter_test.cpp — Step 12 / Task 2
//
// Verifies auto-recenter behaviour: when ownship is projected outside
// the viewport margins, camera snaps (not smooths) to ownship lat/lon.
//
// Follows the project's host-test pattern: g_failures + CHECK + main().
// (No doctest in the host build — see camera_projection_test.cpp.)

#include "core/OwnshipTracker.hpp"
#include "geo/Camera.hpp"

#include <cmath>
#include <cstdio>

using aviation::core::FollowMode;
using aviation::core::OwnshipTracker;
using aviation::geo::Camera;
using aviation::geo::OwnshipState;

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
    // (1) Follow mode + ownship far off-screen -> snap recenter.
    {
        OwnshipTracker t;
        t.setFollowMode(FollowMode::Follow);
        Camera cam;
        cam.lat = -26.1392; cam.lon = 28.2460; cam.zoom = 11.0;
        cam.width = 1024; cam.height = 768;
        OwnshipState own{-31.1392, 33.2460, 0.0, 0.0, true};
        bool modified = t.applyToCamera(own, 0.016, cam);
        CHECK(modified == true, "snap recenter -> modified");
        CHECK(std::fabs(cam.lat - own.lat) < 1e-9, "snap lat == ownship.lat");
        CHECK(std::fabs(cam.lon - own.lon) < 1e-9, "snap lon == ownship.lon");
        CHECK(t.lastWasSnap() == true, "lastWasSnap == true on snap");
    }

    // (2) Ownship near edge but inside margin -> smooth (no snap).
    {
        OwnshipTracker t;
        t.setFollowMode(FollowMode::Follow);
        Camera cam;
        cam.lat = -26.1392; cam.lon = 28.2460; cam.zoom = 11.0;
        cam.width = 1024; cam.height = 768;
        // Ownship 0.1 deg away in lat — projected inside the 48px margin.
        OwnshipState own{-26.2392, 28.2460, 0.0, 0.0, true};
        t.applyToCamera(own, 0.016, cam);
        CHECK(t.lastWasSnap() == false, "inside margin -> no snap");
    }

    // (3) Invalid ownship -> no-op.
    {
        OwnshipTracker t;
        t.setFollowMode(FollowMode::Follow);
        Camera cam;
        cam.lat = -26.1392; cam.lon = 28.2460; cam.zoom = 11.0;
        cam.width = 1024; cam.height = 768;
        OwnshipState own{-31.0, 33.0, 0.0, 0.0, /*valid=*/false};
        bool modified = t.applyToCamera(own, 0.016, cam);
        CHECK(modified == false, "invalid ownship -> not modified");
        CHECK(std::fabs(cam.lat - (-26.1392)) < 1e-9, "lat unchanged on invalid");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_tracker_recenter_test: all checks passed\n");
    return 0;
}