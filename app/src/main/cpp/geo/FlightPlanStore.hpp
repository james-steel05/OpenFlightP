// FlightPlanStore.hpp — in-memory list of flight plans + active id
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Owns the in-memory plan list and the active-plan id. The renderer
// is read-only — it just calls `activePlan()` once per frame and
// walks the returned plan's point list. Writers come from the JNI
// layer (MainActivity on the UI thread). The store has no Quadtree
// (plans are tiny, and we only ever draw the active one), no
// per-type filter, and no visibleIds() — the renderer itself clips
// to the viewport with the same screen-space cull the other
// overlays use.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "geo/FlightPlan.hpp"

namespace aviation::geo {

class FlightPlanStore {
public:
    FlightPlanStore() noexcept = default;
    ~FlightPlanStore() noexcept = default;

    FlightPlanStore(const FlightPlanStore&)            = delete;
    FlightPlanStore& operator=(const FlightPlanStore&) = delete;

    // Replace the whole plan list with `plans`. The active id is
    // preserved if it still references a valid plan; otherwise it
    // is reset to 0 (none).
    void setPlans(const std::vector<FlightPlan>& plans) noexcept;

    // Append a single plan. Returns the assigned id (the index in
    // the internal vector). If the cap is reached, returns 0 and
    // drops the plan.
    std::uint32_t addPlan(const FlightPlan& plan) noexcept;

    // Read-only access to the plan with the given id. Returns
    // nullptr if id is 0 or out of range.
    const FlightPlan* plan(std::uint32_t id) const noexcept;

    // Number of plans currently in the store. The renderer's
    // lastVisibleCount_ mirrors this for the UI status overlay.
    std::size_t size() const noexcept { return plans_.size(); }
    bool        empty() const noexcept { return plans_.empty(); }

    // Set / get the active plan id. 0 means "no active plan" (the
    // renderer skips the draw). The accessor is atomic so the JNI
    // layer can flip it from the UI thread without locking.
    void               setActive(std::uint32_t id) noexcept;
    std::uint32_t      active() const noexcept;
    const FlightPlan*  activePlan() const noexcept;

    // Drop everything. Called from shutdownGl / onPause.
    void close() noexcept;

private:
    std::vector<FlightPlan>      plans_{};
    std::atomic<std::uint32_t>   activeId_{0u};
};

} // namespace aviation::geo
