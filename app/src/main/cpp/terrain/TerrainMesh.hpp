// TerrainMesh.hpp — pre-allocated mesh buffer + adaptive-density
// build (Step 11).
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Backing storage is BSS: 5 MiB vertex buffer + 6 MiB index buffer.
// Allocated once at process startup, never re-allocated per frame.
// build() resets the counters then rasterizes each visible HGT tile
// into the buffer at adaptive density based on camera.zoom.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "geo/Camera.hpp"
#include "terrain/ElevationProvider.hpp"

namespace aviation::terrain {

class TerrainMesh {
public:
    struct Vertex {
        float         clipX;        // [-1, +1] clip space
        float         clipY;        // [-1, +1] clip space
        float         elevMeters;   // meters AMSL, or NaN sentinel for no-data
        float         _pad;         // alignment
        std::uint32_t tileId;       // colormap selector (0..15)
    };

    static constexpr std::size_t kMaxVertsPerTile = 128 * 128;       // 16K
    static constexpr std::size_t kMaxVisibleTiles = 16;
    static constexpr std::size_t kMaxVerts   = kMaxVertsPerTile * kMaxVisibleTiles; // 256K
    static constexpr std::size_t kMaxIndices = kMaxVerts * 6;       // 2 tris per quad

    TerrainMesh() noexcept;

    // Reset the vertex/index counters. Does NOT zero the backing
    // storage (the new data overwrites stale values).
    void reset() noexcept;

    // Sample elevation from `prov` and produce a mesh covering all
    // visible tiles returned by `prov.visibleTileKeys(camera.visibleBbox())`.
    // Mesh density is adaptive to camera.zoom:
    //   zoom <  10  -> 32x32 per tile (1K verts, 2K tris)
    //   zoom 10-12 -> 64x64 per tile (4K verts, 8K tris)
    //   zoom >= 13 -> 128x128 per tile (16K verts, 32K tris)
    // Returns the number of indices emitted; the renderer draws
    // `glDrawElements(GL_TRIANGLES, nIndices, GL_UNSIGNED_INT, ...)`.
    // Returns 0 if no tiles are visible or prov is empty.
    std::size_t build(const geo::Camera& cam,
                      const ElevationProvider& prov) noexcept;

    const Vertex*        vertices()  const noexcept { return verts_; }
    const std::uint32_t* indices()   const noexcept { return indices_; }
    std::size_t          vertexCount() const noexcept { return nVerts_; }
    std::size_t          indexCount()  const noexcept { return nIndices_; }

private:
    Vertex         verts_[kMaxVerts]{};
    std::uint32_t indices_[kMaxIndices]{};
    std::size_t   nVerts_   = 0;
    std::size_t   nIndices_ = 0;
};

} // namespace aviation::terrain
