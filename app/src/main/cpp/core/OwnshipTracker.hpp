// OwnshipTracker.hpp — Step 12
//
// Tracks the engine's follow-mode and orientation-mode state, and
// applies the per-tick smooth-follow math to the camera. Lives in
// Engine::GlState PIMPL; both atomic-backed enums are safe to set
// from any thread.
//
// Smooth-follow uses a critically-damped exponential (not a position
// lerp) to avoid rubber-banding under GPS jitter. Tau ≈ 250 ms.

#pragma once

#include <atomic>

#include "geo/Camera.hpp"
#include "geo/OwnshipStore.hpp"

namespace aviation::core {

enum class FollowMode      : int { Off = 0, Follow = 1 };
enum class OrientationMode : int { NorthUp = 0, HeadingUp = 1 };

// Smoothing rate constant. Higher = faster lock-on, more jitter visible.
// 4.0 / sec gives tau ≈ 250 ms — perceptibly instant, no jitter.
inline constexpr double kFollowRatePerSec = 4.0;

// Margin (px) inside which the camera is considered "centred enough"
// that we don't snap-recenter. 48 px ≈ one 24-dp icon on each side.
inline constexpr double kRecenterMarginPx = 48.0;

class OwnshipTracker {
public:
    OwnshipTracker() = default;

    OwnshipTracker(const OwnshipTracker&)            = delete;
    OwnshipTracker& operator=(const OwnshipTracker&) = delete;

    void setFollowMode(FollowMode m) noexcept {
        followMode_.store(m, std::memory_order_relaxed);
    }
    void setOrientationMode(OrientationMode m) noexcept {
        orientationMode_.store(m, std::memory_order_relaxed);
    }
    FollowMode      followMode()      const noexcept { return followMode_.load(std::memory_order_relaxed); }
    OrientationMode orientationMode() const noexcept { return orientationMode_.load(std::memory_order_relaxed); }

    // Apply follow + heading-up transforms to the camera. dtSec is
    // seconds since last tick. Reads ownship from the snapshot (already
    // consistent). Mutates `cam`. Returns true iff camera was modified.
    bool applyToCamera(const geo::OwnshipState& ownship, double dtSec,
                       geo::Camera& cam) const noexcept;

    // True iff the last applyToCamera snapped (recenter). Suppresses
    // smooth chevron animation on the snap frame.
    bool lastWasSnap() const noexcept { return lastSnap_; }

private:
    std::atomic<FollowMode>      followMode_      { FollowMode::Off };
    std::atomic<OrientationMode> orientationMode_ { OrientationMode::NorthUp };
    mutable bool lastSnap_ = false;
};

} // namespace aviation::core