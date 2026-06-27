// ElevationProvider.hpp — bounded HGT tile cache + bilinear query (M4 / Step 6)
//
// Satisfies: T-FR-04 ("Elevation Queries: Provide immediate bilinear
//            interpolation functions to retrieve ground elevation in
//            meters based on active coordinate parameters.").
//
// Holds up to kMaxHgtTiles HgtTile objects in memory and answers
// queryElevation(lat, lon) by selecting the tile that contains the
// point, sampling the four surrounding grid points, and bilinearly
// interpolating. If the point falls outside every loaded tile, or
// the surrounding samples are all kHgtNoData, returns NaN so the
// caller can distinguish "not loaded" from "loaded and zero".

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "geometry/Quadtree.hpp"
#include "terrain/HgtTypes.hpp"

namespace aviation::terrain {

// 1°×1° tile identifier (south-west corner). Used by the
// terrain renderer to enumerate which HGT tiles are visible.
struct TileKey {
    double southLat;  // north-positive latitude of southern edge
    double westLon;   // East-positive longitude of western edge
};

class ElevationProvider {
public:
    ElevationProvider() noexcept = default;
    ~ElevationProvider() noexcept = default;

    ElevationProvider(const ElevationProvider&)            = delete;
    ElevationProvider& operator=(const ElevationProvider&) = delete;

    // Parse the file at `path` and add it to the cache. Returns true
    // on success. If the cache is full, replaces the oldest tile
    // (FIFO — bounded memory, DO-178C §3.2). Path is stored so a
    // reload can re-resolve the file.
    //
    // Step 11: `load()` delegates to `loadFromMemory()` after reading
    // the file into a heap string — the downsample logic lives in
    // one place.
    bool load(const std::string& path) noexcept;

    // Parse the bytes in `text` and add the tile to the cache.
    // `filename` is parsed by HgtParser to recover the tile origin
    // (southLat, westLon) — pass just the basename (e.g.
    // "S26E028.hgt"). The text bytes are parsed in-memory; no
    // filesystem write.
    bool loadFromMemory(const std::string& text,
                        const std::string& filename) noexcept;

    void clear() noexcept;
    std::size_t size() const noexcept;
    bool empty() const noexcept;

    // Sample elevation in meters at (latSigned, lonSigned) with the
    // project convention (north-positive latitude, East-positive
    // longitude; matches `geometry::kSAFrame{-35, -22, 16, 33}` and
    // the slippy inverse projection). Returns NaN if the point falls
    // outside every loaded tile, or if all four corner samples are
    // kHgtNoData.
    //
    // Step 11 / C2: this is the full 3601x3601 bilinear sampler —
    // kept for callers (tests, diagnostics) that need the precise
    // value. TerrainMesh::build uses queryElevationFromDownsampled
    // instead so per-vertex sampling is O(1) per call instead of
    // O(28x28).
    double queryElevation(double latSigned, double lonSigned) const noexcept;

    // Nearest-neighbour sampler on the pre-baked 128x128 downsample
    // (slot.tile.downsampled[r * kDownsampleSize + c]). Returns NaN
    // if no tile contains the point or the selected downsample cell
    // is kHgtNoData. Used by TerrainMesh::build to keep per-frame
    // sampling cost O(visible_verts) at zoom >= 13.
    double queryElevationFromDownsampled(double latSigned,
                                         double lonSigned) const noexcept;

    // FIFO replacement: each slot holds the path it was loaded from
    // (for diagnostics) plus the parsed tile. The order of `tiles_`
    // is oldest-first; the next eviction hits `tiles_.front()`.
    // Exposed (public) so the translation-unit-local `findTile`
    // helper in ElevationProvider.cpp can index the vector without
    // needing a friend declaration.
    struct Slot {
        std::string path;
        HgtTile     tile;
    };

    // Pure function over the loaded tile set. Returns the set of
    // 1°×1° HGT tiles whose AABB intersects `viewport`. Output is
    // bounded to 32 entries (covers zoom 5+). On an empty provider,
    // n == 0.
    void visibleTileKeys(const aviation::geometry::Bounds<double>& viewport,
                         std::array<TileKey, 32>& out,
                         std::size_t& n) const noexcept;

private:
    // Step 11 / C1: a background thread (MainActivity.onResume spawns
    // `new Thread(...)` for the asset walk) writes via loadFromMemory,
    // while the GL thread reads via visibleTileKeys + size + empty
    // from Engine::tick. Concurrent push_back (which may reallocate)
    // and range-for over `tiles_` is UB. The mutex is non-recursive:
    // every operation that touches `tiles_` takes it briefly, and
    // no internal code path re-enters the same lock.
    mutable std::mutex       tilesMutex_;
    std::vector<Slot>        tiles_;
};

} // namespace aviation::terrain
