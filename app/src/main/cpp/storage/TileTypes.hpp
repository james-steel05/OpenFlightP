// TileTypes.hpp — shared types for the storage layer (M2 / Step 2)
//
// Satisfies: H-FR-01 (Hybrid Map Streaming & Offline Download Engine)
//
// Every type, constant, and pre-allocated buffer upper bound used by the
// storage pipeline is declared here so the per-task implementer sees the
// same names and shapes the rest of the engine relies on.

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace aviation::storage {

// Z (zoom) is small — 0..22 covers Slippy Map / WMTS. We store as uint8_t.
struct TileKey {
    std::uint8_t  z;
    std::uint32_t x;
    std::uint32_t y;
};

// Equality + hash for use in unordered containers.
inline bool operator==(const TileKey& a, const TileKey& b) noexcept {
    return a.z == b.z && a.x == b.x && a.y == b.y;
}

struct TileKeyHash {
    std::size_t operator()(const TileKey& k) const noexcept {
        // FNV-1a 64-bit. Deterministic, no allocations.
        std::uint64_t h = 1469598103934665603ULL;
        auto mix = [&h](std::uint64_t v) {
            h ^= v;
            h *= 1099511628211ULL;
        };
        mix(static_cast<std::uint64_t>(k.z));
        mix(static_cast<std::uint64_t>(k.x));
        mix(static_cast<std::uint64_t>(k.y));
        return static_cast<std::size_t>(h);
    }
};

// A tile body plus the time it was last touched (used by the LRU policy).
struct TileBlob {
    std::vector<std::uint8_t> bytes;
    std::chrono::steady_clock::time_point lastAccess;
};

// Hard upper bounds (DO-178C §3.2 Bounded Execution Loops).
// All declared here so a reviewer can audit them in one place.
constexpr std::size_t       kMaxTileBytes     = 512 * 1024;                       // 512 KB single-tile ceiling
constexpr std::size_t       kHttpReadChunkBytes = 16  * 1024;                     // read-buffer step
constexpr std::size_t       kCacheMaxBytes    = 500ULL * 1024ULL * 1024ULL;       // 500 MB eviction trigger
constexpr std::size_t       kCacheTargetBytes = 400ULL * 1024ULL * 1024ULL;       // 400 MB post-eviction target
constexpr std::chrono::seconds kCachePollInterval{5};                            // poll every 5 s
constexpr std::uint32_t    kMaxCacheRows      = 8'000'000;                       // hard row cap

} // namespace aviation::storage
