// FlightPlan.hpp — user-saved flight plans + their active overlay
//                 (Phase 2 follow-up)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// A flight plan is a list of geographic points (start + N waypoints +
// end) that the user picked off the map. The plan is identified by a
// 32-bit id assigned at creation time; the active plan is the one
// whose line + markers are drawn on the map. The store is the single
// owner of the in-memory plan list; the renderer snapshots the active
// plan's points once per frame and projects them through the same
// camera as the rest of the overlays.
//
// Storage shape is intentionally simple — `std::vector<FlightPlan>`
// indexed by id. Plans are small (a handful of points each) and the
// expected population is in the tens, not thousands, so linear scans
// and one full copy per `setActive` are fine. The Java side keeps its
// own JSON copy on disk; the engine never reads or writes it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aviation::geo {

// One user-chosen point on the map. latDD / lonDD follow the project
// convention used by Camera.hpp and the parser types.
struct FlightPlanPoint {
    double latDD = 0.0;
    double lonDD = 0.0;
};

// A single flight plan: a name (for the UI list) and an ordered list
// of points. The first point is the start, the last is the end, the
// middle are waypoints.
struct FlightPlan {
    std::uint32_t            id   = 0;
    std::string              name{};
    std::vector<FlightPlanPoint> points{};

    // True when this plan is in the middle of being edited — the
    // renderer still draws it (so the user sees the line as they
    // drop points), but the editor flag is exposed for UI to label
    // it as 'unsaved' if it ever wants to. Currently unused by the
    // renderer.
    bool draft = false;
};

// Hard upper bound on plans kept in memory. Small because the UI
// shows them as a vertical list and the on-disk JSON is the source
// of truth; the engine only needs the active plan + a small cache.
inline constexpr std::uint32_t kMaxFlightPlans = 64;

// Hard upper bound on points per plan. 64 is way more than any
// realistic flight; the cap exists so a corrupted JSON can't blow
// the renderer's pre-allocated VBO.
inline constexpr std::uint32_t kMaxPointsPerPlan = 64;

} // namespace aviation::geo
