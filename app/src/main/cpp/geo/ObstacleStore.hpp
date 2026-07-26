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

#include <atomic>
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

    // Quadtree-index a pre-parsed record set. Used by the JNI worker
    // thread that parses the 10.6 MB asset CSV off the GL thread so
    // the first tick's loadFromText does not block the frame budget
    // (and is not preempted mid-parse by a surface-lifecycle event).
    // Returns false on an empty input vector.
    bool loadFromRecords(
        const std::vector<aviation::parser::Obstacle>& records) noexcept;

    // Drop everything (called from onPause).
    void close() noexcept;

    // Per-type filter. bit i corresponds to the i-th entry in
    // ObstacleType (see parser/ObstacleTypes.hpp). Default is "all
    // on" (0xFFFFFFFF). Atomic so the JNI setter can race with the
    // GL thread's visibleIds() call. A bit value of 1 means the
    // type is visible.
    void setTypeFilter(std::uint32_t mask) noexcept;
    std::uint32_t typeFilter() const noexcept;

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
    std::atomic<std::uint32_t> typeFilter_{0xFFFFFFFFu};
    aviation::geometry::Quadtree            index_{};
};

/**
 * Minimal snapshot of one obstacle record — the trimmed
 * fields the Java side needs for the alert evaluator.
 * Mirrors {@code aviation::parser::Obstacle} but only the
 * fields the alert path actually reads, kept by value to
 * avoid handing out pointers into the store's records_ vec
 * (which could reallocate on load).
 */
struct ObstacleInfo {
    std::uint32_t id          = 0u;
    double        latDD       = 0.0;
    double        lonDD       = 0.0;
    double        heightMSLFt = 0.0;   // obstacle top, MSL, feet
};

} // namespace aviation::geo