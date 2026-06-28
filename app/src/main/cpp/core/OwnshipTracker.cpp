// OwnshipTracker.cpp — Step 12

#include "core/OwnshipTracker.hpp"

#include <cmath>

namespace aviation::core {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

bool OwnshipTracker::applyToCamera(const geo::OwnshipState& ownship,
                                   double dtSec,
                                   geo::Camera& cam) const noexcept {
    // Apply orientation mode unconditionally (even when not following) so
    // a free pan doesn't fight the heading-up rotation.
    if (orientationMode() == OrientationMode::HeadingUp && ownship.valid) {
        cam.headingOffsetRad = ownship.headingDeg * (kPi / 180.0);
    } else {
        cam.headingOffsetRad = 0.0;
    }

    if (followMode() == FollowMode::Off || !ownship.valid) {
        lastSnap_ = false;
        return false;
    }

    // Project ownship to screen to decide whether to recenter.
    double sx = 0.0, sy = 0.0;
    cam.worldToScreen(ownship.lat, ownship.lon, sx, sy);
    const bool offScreen =
        sx < kRecenterMarginPx ||
        sx > static_cast<double>(cam.width)  - kRecenterMarginPx ||
        sy < kRecenterMarginPx ||
        sy > static_cast<double>(cam.height) - kRecenterMarginPx;

    if (offScreen) {
        cam.lat = ownship.lat;
        cam.lon = ownship.lon;
        lastSnap_ = true;
        return true;
    }

    // Critically-damped exponential smoothing. Framerate-independent.
    double alpha = 1.0 - std::exp(-kFollowRatePerSec * dtSec);
    cam.lat += (ownship.lat - cam.lat) * alpha;
    cam.lon += (ownship.lon - cam.lon) * alpha;
    lastSnap_ = false;
    return true;
}

} // namespace aviation::core