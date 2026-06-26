// ObstacleStore.hpp — parse + Quadtree-index obstacles (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Owns the in-memory set of SACAA obstacles loaded from a single CSV
// asset. Each obstacle is inserted into a Quadtree (with a ~50 m AABB
// matching nativeLoadObstacles) for fast visible-bbox queries.
//
// The store is single-shot: loadFromText() builds the index from
// scratch, close() tears it down. Re-loading after close() is supported
// via Quadtree::reset().

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "geo/AirspaceRenderer.hpp" // provides aviation::geo::Rgba8
#include "geometry/Quadtree.hpp"
#include "parser/ObstacleTypes.hpp"

namespace aviation::geo {

// Rgba8 is declared in geo/AirspaceRenderer.hpp (shared within
// aviation::geo). Do NOT redeclare it here — a duplicate definition
// in the same namespace causes an NDK build error.

// Map a SACAA obstacle type string to a type-coded RGBA color.
// Case-insensitive substring match in priority order; the FIRST
// matching key wins. See spec §"Color mapping" for the priority list.
Rgba8 obstacleColor(const std::string& type) noexcept;

class ObstacleStore {
public:
    static constexpr std::size_t kMaxVisibleObstacles = 512;

    ObstacleStore() = default;
    ~ObstacleStore() = default;

    ObstacleStore(const ObstacleStore&)            = delete;
    ObstacleStore& operator=(const ObstacleStore&) = delete;

    // Parse + Quadtree-index an in-memory CSV payload. Returns false
    // on empty dataset (the renderer treats empty as "skip overlay").
    bool loadFromText(const std::string& csv) noexcept;

    // Drop everything (called from onPause).
    void close() noexcept;

    // Quadtree query: ids of obstacles whose AABB intersects `range`.
    // Output is bounded to kMaxVisibleObstacles=512 per query.
    void visibleIds(const aviation::geometry::Bounds<double>& range,
                    std::vector<std::uint32_t>& out) const noexcept;

    // Direct accessors (no copy).
    const aviation::parser::Obstacle& record(std::uint32_t id) const noexcept;
    std::size_t                       size()  const noexcept { return records_.size(); }
    bool                              empty() const noexcept { return records_.empty(); }

private:
    std::vector<aviation::parser::Obstacle> records_{};
    aviation::geometry::Quadtree            index_{};
};

} // namespace aviation::geo