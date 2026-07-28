// NavaidStore.hpp — OFMX-derived VOR/DME/NDB index (Phase E)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Mirror of AerodromeStore (Phase 2). The store owns the in-memory
// set of navigational aids loaded from a single CSV asset. Each
// facility is inserted into a Quadtree (with a ~50 m AABB pad) for
// fast visible-bbox queries AND for the tap-to-inspect hit-test path
// (Engine::nearestNavaid).
//
// The store has no type-coded colour helper — the renderer uses
// shape (hexagon-and-dot for VOR/DME, filled dot for NDB) as the
// primary visual cue and ring colour (blue) is shared across all
// types.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "geometry/Quadtree.hpp"
#include "parser/NavaidTypes.hpp"

namespace aviation::geo {

class NavaidStore {
public:
    // Cap on visible facilities per frame. Smaller than AerodromeStore
    // (64) because navaids are sparser — ~53 in the FA region vs ~460
    // aerodromes. 32 leaves plenty of headroom for dense VOR clusters
    // around JNB / CPT (typically 3-5 visible at once).
    static constexpr std::size_t kMaxVisibleNavaids = 32;

    NavaidStore() = default;
    ~NavaidStore() = default;

    NavaidStore(const NavaidStore&)            = delete;
    NavaidStore& operator=(const NavaidStore&) = delete;

    // Parse + Quadtree-index an in-memory CSV payload. Returns false
    // on empty dataset (the renderer treats empty as "skip overlay").
    bool loadFromText(const std::string& csv) noexcept;

    // Quadtree-index a pre-parsed record set. Used by the JNI worker
    // thread that parses the asset CSV off the GL thread.
    bool loadFromRecords(
        const std::vector<aviation::parser::Navaid>& records) noexcept;

    // Drop everything (called from onPause).
    void close() noexcept;

    // Per-type filter. bit 0 = VOR, 1 = VOR-DME, 2 = DME,
    // 3 = NDB, 4 = TACAN, 5 = other. Default 0xFFFFFFFF (all on).
    // Atomic so the JNI setter can race with the GL thread's
    // visibleIds() call.
    void setTypeFilter(std::uint32_t mask) noexcept;
    std::uint32_t typeFilter() const noexcept;

    // Quadtree query: ids of navaids whose AABB intersects `range`.
    // Output is bounded to kMaxVisibleNavaids=32 per query.
    void visibleIds(const aviation::geometry::Bounds<double>& range,
                    std::vector<std::uint32_t>& out) const noexcept;

    // Nearest-facility query for the tap-to-inspect path. Same Quadtree
    // walk as visibleIds, but the caller filters by screen-space
    // distance and selects the closest one. Returns the count of
    // candidate ids (truncated to maxOut). The caller is responsible
    // for the screen-space distance check.
    std::size_t nearestInRadius(
        const aviation::geometry::Bounds<double>& range,
        std::vector<std::uint32_t>& out,
        std::size_t maxOut) const noexcept;

    // Direct accessors (no copy).
    const aviation::parser::Navaid& record(std::uint32_t id) const noexcept;
    std::size_t                     size()  const noexcept { return records_.size(); }
    bool                            empty() const noexcept { return records_.empty(); }

private:
    std::vector<aviation::parser::Navaid> records_{};
    aviation::geometry::Quadtree          index_{};
    std::atomic<std::uint32_t> typeFilter_{0xFFFFFFFFu};
};

} // namespace aviation::geo
