// Quadtree.hpp — AABB spatial index for SACAA obstacles (M3 / Step 3)
//
// Satisfies: O-FR-03 ("Spatial Partitioning: Populate obstacles
//            dynamically into a native C++ Quadtree spatial index
//            structure to allow for O(log N) bounding-box querying
//            times.")
//
// Hard-bounded to the South Africa operational frame:
//   lat ∈ [-35°, -22°], lon ∈ [16°, 33°]
// (per build_plan §3 Step 3).

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace aviation::geometry {

template <typename T>
struct Bounds {
    T minLat, maxLat;
    T minLon, maxLon;

    constexpr bool contains(T lat, T lon) const noexcept {
        return lat >= minLat && lat <= maxLat
            && lon >= minLon && lon <= maxLon;
    }
    constexpr bool contains(const Bounds& o) const noexcept {
        return o.minLat >= minLat && o.maxLat <= maxLat
            && o.minLon >= minLon && o.maxLon <= maxLon;
    }
    constexpr bool intersects(const Bounds& o) const noexcept {
        return !(o.minLat > maxLat || o.maxLat < minLat
              || o.minLon > maxLon || o.maxLon < minLon);
    }
};

inline constexpr Bounds<double> kSAFrame{
    -35.0, -22.0,
     16.0,  33.0
};

constexpr std::uint32_t kLeafCapacity = 8;
constexpr std::uint32_t kMaxDepth     = 12;

class Quadtree {
public:
    explicit Quadtree(Bounds<double> frame = kSAFrame) noexcept;
    ~Quadtree() noexcept;

    Quadtree(const Quadtree&)            = delete;
    Quadtree& operator=(const Quadtree&) = delete;

    bool insert(Bounds<double> bounds, std::uint32_t id) noexcept;

    void query(Bounds<double> range, std::vector<std::uint32_t>& out) const;

    std::size_t size()  const noexcept { return size_; }
    bool        empty() const noexcept { return size_ == 0; }
    void        clear() noexcept;

    // Re-initialize the root frame after a clear() so the tree can be
    // rebuilt. Step 9 / Task 2: AirspaceStore::load() calls close() then
    // reset() before re-populating.
    void        reset(Bounds<double> frame = kSAFrame) noexcept;

private:
    struct Entry {
        Bounds<double> bounds;
        std::uint32_t  id;
    };

    struct Node {
        Bounds<double>        frame;
        std::array<Node*, 4>  children{};   // NW, NE, SW, SE
        std::vector<Entry>    entries;
        bool                  isLeaf = true;
        std::uint32_t         depth  = 0;
    };

    void   clearNode(Node* n) noexcept;
    bool   insertInto(Node* n, const Entry& e) noexcept;
    void   subdivide(Node* n) noexcept;
    void   queryNode(const Node* n, const Bounds<double>& range,
                     std::vector<std::uint32_t>& out) const;

    Node*       root_ = nullptr;
    std::size_t size_ = 0;
};

} // namespace aviation::geometry