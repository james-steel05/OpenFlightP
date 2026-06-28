// ownship_tracker_smooth_follow_test.cpp — Step 12 / Task 2
//
// Verifies exponential smooth-follow converges toward ownship within
// 30 ticks to <1 deg accuracy, and is framerate-independent.
//
// Follows the project's host-test pattern: g_failures + CHECK + main().
// (No doctest in the host build — see camera_projection_test.cpp.)

#include "core/OwnshipTracker.hpp"
#include "geo/Camera.hpp"

#include <cmath>
#include <cstdio>

using aviation::core::FollowMode;
using aviation::core::OrientationMode;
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
} // namespace

int main() {
    // (1) Off mode is a no-op.
    {
        OwnshipTracker t;
        Camera cam;
        cam.lat = -26.1; cam.lon = 28.2;
        OwnshipState own{-26.5, 28.6, 90.0, 10.0, true};
        bool modified = t.applyToCamera(own, 0.016, cam);
        CHECK(modified == false, "off mode -> not modified");
        CHECK(std::fabs(cam.lat - (-26.1)) < 1e-9, "off mode lat unchanged");
        CHECK(std::fabs(cam.lon -   28.2)  < 1e-9, "off mode lon unchanged");
    }

    // (2) Follow mode smooths toward ownship over 30 ticks.
    {
        OwnshipTracker t;
        t.setFollowMode(FollowMode::Follow);
        Camera cam;
        cam.lat = -26.1; cam.lon = 28.2;
        cam.width = 1024; cam.height = 768;
        // Ownship ~0.4 deg away — well inside any viewport at zoom 11.
        OwnshipState own{-26.5, 28.6, 90.0, 10.0, true};

        for (int i = 0; i < 30; ++i) {
            t.applyToCamera(own, 16.67 / 1000.0, cam);
        }
        CHECK(std::abs(cam.lat - own.lat) < 0.1, "lat converged");
        CHECK(std::abs(cam.lon - own.lon) < 0.1, "lon converged");
        CHECK(t.lastWasSnap() == false, "no snap on in-viewport ownship");
    }

    // (3) Smoothing is framerate-independent.
    {
        auto runAt = [](double hz, int ticks) {
            OwnshipTracker t;
            t.setFollowMode(FollowMode::Follow);
            Camera cam;
            cam.lat = -26.1; cam.lon = 28.2;
            cam.width = 1024; cam.height = 768;
            OwnshipState own{-26.5, 28.6, 90.0, 10.0, true};
            for (int i = 0; i < ticks; ++i) {
                t.applyToCamera(own, 1.0 / hz, cam);
            }
            return cam.lat;
        };
        double latAt30 = runAt(30.0, 15);
        double latAt60 = runAt(60.0, 30);
        CHECK(std::abs(latAt30 - latAt60) < 0.01,
              "30 Hz and 60 Hz converge to within 1%");
    }

    // (4) HeadingUp mode sets headingOffsetRad from ownship heading.
    {
        OwnshipTracker t;
        t.setFollowMode(FollowMode::Follow);
        t.setOrientationMode(OrientationMode::HeadingUp);
        Camera cam;
        cam.lat = -26.1; cam.lon = 28.2;
        cam.width = 1024; cam.height = 768;
        cam.headingOffsetRad = 0.0;
        OwnshipState own{-26.2, 28.3, 90.0, 10.0, true};
        t.applyToCamera(own, 0.016, cam);
        CHECK(std::fabs(cam.headingOffsetRad - (kPi / 2.0)) < 1e-3,
              "HeadingUp 90 deg -> pi/2 rad");
    }

    // (5) NorthUp mode leaves headingOffsetRad at 0.
    {
        OwnshipTracker t;
        t.setFollowMode(FollowMode::Follow);
        t.setOrientationMode(OrientationMode::NorthUp);
        Camera cam;
        cam.lat = -26.1; cam.lon = 28.2;
        cam.width = 1024; cam.height = 768;
        cam.headingOffsetRad = 1.5; // pre-set non-zero
        OwnshipState own{-26.2, 28.3, 90.0, 10.0, true};
        t.applyToCamera(own, 0.016, cam);
        CHECK(cam.headingOffsetRad == 0.0, "NorthUp zeroes headingOffsetRad");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_tracker_smooth_follow_test: all checks passed\n");
    return 0;
}