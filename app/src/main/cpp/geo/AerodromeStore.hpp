// AerodromeStore.hpp — OPMX-derived aerodromes + Quadtree index (Phase 2)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Mirror of ObstacleStore (Step 10). The store owns the in-memory set
// of aerodromes/helistops loaded from a single CSV asset. Each
// facility is inserted into a Quadtree (with a ~50 m AABB pad) for
// fast visible-bbox queries AND for the tap-to-insect hit-test path
// (Engine::nearestAerodrome).

#pragma once

#include <cstddef>
#include <cstdint>
#include <atomic>
#include <string>
#include <vector>

#include "geo/AirspaceRenderer.hpp" // provides aviation::geo::Rgba8
#include "geometry/Quadtree.hpp"
#include "parser/AerodromeTypes.hpp"

namespace aviation::geo {

// Map an OPMX codeType to a type-coded RGBA color. Single key: both
// AD and HP get the same cyan-by-default colour; the renderer
// distinguishes them by shape (square vs circle), not colour.
Rgba8 aerodromeColor(const std::string& type) noexcept;

class AerodromeStore {
public:
    // Cap on visible facilities per frame. Way smaller than obstacles
    // (512) because there are orders of magnitude fewer aerodromes —
    // ~460 in the FA region vs ~40k obstacles. 64 leaves plenty of
    // headroom for dense clusters around JNB / CPT.
    static constexpr std::size_t kMaxVisibleAerodromes = 64;

    AerodromeStore() = default;
    ~AerodromeStore() = default;

    AerodromeStore(const AerodromeStore&)            = delete;
    AerodromeStore& operator=(const AerodromeStore&) = delete;

    // Parse + Quadtree-index an in-memory CSV payload. Returns false
    // on empty dataset (the renderer treats empty as "skip overlay").
    bool loadFromText(const std::string& csv) noexcept;

    // Quadtree-index a pre-parsed record set. Used by the JNI worker
    // thread that parses the asset CSV off the GL thread.
    bool loadFromRecords(
        const std::vector<aviation::parser::Aerodrome>& records) noexcept;

    // Drop everything (called from onPause).
    void close() noexcept;

    // Per-type filter. bit 0 = AD (aerodrome), bit 1 = HP (helistop).
    // Default 0xFFFFFFFF (both on). The renderer drives AD with
    // a blue tick-circle and HP with a green tick-circle + white
    // "H" — see AerodromeRenderer for the draw. The store only
    // gates visibility; the renderer reads the type directly to
    // pick colour/shape.
    void setTypeFilter(std::uint32_t mask) noexcept;
    std::uint32_t typeFilter() const noexcept;

    // Quadtree query: ids of aerodromes whose AABB intersects
    // `range`. Output is bounded to kMaxVisibleAerodromes=64 per query.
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
    const aviation::parser::Aerodrome& record(std::uint32_t id) const noexcept;
    std::size_t                        size()  const noexcept { return records_.size(); }
    bool                               empty() const noexcept { return records_.empty(); }

private:
    std::vector<aviation::parser::Aerodrome> records_{};
    aviation::geometry::Quadtree             index_{};
    std::atomic<std::uint32_t> typeFilter_{0xFFFFFFFFu};
};

} // namespace aviation::geo
