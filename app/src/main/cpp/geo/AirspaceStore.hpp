// AirspaceStore.hpp — parse + tessellate + Quadtree-index airspaces (Step 9)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Owns the in-memory set of airspaces loaded from a single OpenAIR asset.
// Each airspace is tessellated once at load time and indexed by its
// geographic bbox in a Quadtree for fast visible-bbox queries.
//
// The store is single-shot: load() builds the index from scratch, close()
// tears it down. Re-loading after close() is supported via Quadtree::reset()
// (re-initializes the root frame so a fresh build can proceed).

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "geometry/Quadtree.hpp"
#include "parser/AirspaceTypes.hpp"

namespace aviation::geo {

struct AirspaceRecord {
    aviation::parser::Airspace           airspace;
    std::vector<std::uint32_t>           indices;
    aviation::geometry::Bounds<double>   bbox;
};

class AirspaceStore {
public:
    static constexpr std::size_t kMaxVisibleIds = 64;

    bool load(const std::string& path) noexcept;

    // Parse + index an in-memory OpenAIR text payload. Equivalent to
    // load(path) but without the file I/O step. Used by the JNI layer
    // after reading the bundled asset via AAssetManager.
    bool loadFromText(const std::string& text) noexcept;

    void close() noexcept;

    void visibleIds(const aviation::geometry::Bounds<double>& range,
                    std::vector<std::uint32_t>& out) const noexcept;

    const AirspaceRecord& record(std::uint32_t id) const noexcept;
    std::size_t           size()  const noexcept { return size_; }
    bool                  empty() const noexcept { return size_ == 0; }

private:
    std::vector<AirspaceRecord>     records_;
    aviation::geometry::Quadtree    index_;
    std::size_t                    size_ = 0;
};

} // namespace aviation::geo