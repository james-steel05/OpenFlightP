// TileCache.hpp — RGBA8 + GL texture LRU (Step 8)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// A bounded LRU cache of GL texture handles keyed by storage::TileKey.
// The cache stores an `std::function` loader which it calls on a miss
// to fetch the decoded RGBA8 pixels; on a hit it returns the cached
// handle and bumps the entry to the head of the LRU list.
//
// The texture upload path is implemented in TileCache.cpp; on the
// Android build it uses real GLES 3 symbols, on the host build the
// GL calls are routed through `host_gl*` no-op stubs so this header
// can be tested without an EGL/GL context.
//
// Project coordinate convention: north-positive latitude, East-positive
// longitude (matches `geometry::kSAFrame{-35, -22, 16, 33}` and the
// slippy inverse projection). Tile keys are interpreted identically by
// Camera::visibleTiles and the storage layer.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <unordered_map>
#include <vector>

#include "storage/TileTypes.hpp"

namespace aviation::geo {

class TileCache {
public:
    static constexpr std::size_t kMaxCachedTiles = 64;

    // Loader callback: returns true on success; fills `rgbaOut` with
    // RGBA8 pixels, sets `w`/`h`. Called only on cache miss.
    using Loader = std::function<bool(const storage::TileKey&,
                                      std::vector<std::uint8_t>&,
                                      std::uint32_t& w,
                                      std::uint32_t& h)>;

    // Bounded ctor. `loader` is stored; the cache calls it on miss.
    explicit TileCache(Loader loader) noexcept;

    // Get-or-load a tile. Returns the GL texture handle (or 0 on
    // failure). On cache miss, calls `loader`; on cache hit, returns
    // the cached handle and bumps LRU order.
    std::uint32_t textureHandle(const storage::TileKey& key) noexcept;

    // Drop everything not in `keep`. O(n).
    void evictExcept(const std::vector<storage::TileKey>& keep) noexcept;

    // Drop everything. Call on context loss.
    void clear() noexcept;

    // Total cached texture count (for status display).
    std::size_t size() const noexcept { return lru_.size(); }

private:
    struct Entry {
        storage::TileKey        key;
        std::uint32_t           texture;
        std::array<std::uint8_t, 4> dims; // w0,h0,w1,h1 placeholder (not used at host)
    };
    using ListIter = std::list<Entry>::iterator;
    Loader loader_;
    std::list<Entry> lru_;
    std::unordered_map<storage::TileKey, ListIter,
                       storage::TileKeyHash> map_;
};

} // namespace aviation::geo
