// FlightPlanStore.cpp — see FlightPlanStore.hpp for design notes.
//
// Tiny store; all the complexity is in the renderer.

#include "geo/FlightPlanStore.hpp"

#include <utility>

namespace aviation::geo {

void FlightPlanStore::setPlans(const std::vector<FlightPlan>& plans) noexcept {
    plans_ = plans;
    // Preserve active if it still points at a valid plan; else 0.
    const std::uint32_t cur = activeId_.load(std::memory_order_relaxed);
    if (cur == 0u || cur > plans_.size()) {
        activeId_.store(0u, std::memory_order_relaxed);
    }
}

std::uint32_t FlightPlanStore::addPlan(const FlightPlan& plan) noexcept {
    if (plans_.size() >= kMaxFlightPlans) return 0u;
    if (plan.points.size() > kMaxPointsPerPlan) return 0u;
    plans_.push_back(plan);
    // The id is the 1-based index so 0 stays reserved for "none".
    return static_cast<std::uint32_t>(plans_.size());
}

const FlightPlan* FlightPlanStore::plan(std::uint32_t id) const noexcept {
    if (id == 0u || id > plans_.size()) return nullptr;
    return &plans_[static_cast<std::size_t>(id - 1u)];
}

void FlightPlanStore::setActive(std::uint32_t id) noexcept {
    if (id != 0u && id > plans_.size()) return;
    activeId_.store(id, std::memory_order_relaxed);
}

std::uint32_t FlightPlanStore::active() const noexcept {
    return activeId_.load(std::memory_order_relaxed);
}

const FlightPlan* FlightPlanStore::activePlan() const noexcept {
    return plan(activeId_.load(std::memory_order_relaxed));
}

void FlightPlanStore::close() noexcept {
    plans_.clear();
    activeId_.store(0u, std::memory_order_relaxed);
}

} // namespace aviation::geo
