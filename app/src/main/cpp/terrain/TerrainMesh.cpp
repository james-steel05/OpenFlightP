// TerrainMesh.cpp — implementation (Step 11)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)

#include "terrain/TerrainMesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "geometry/Quadtree.hpp"

namespace aviation::terrain {

namespace {

// South Africa operational frame (matches geometry::kSAFrame). Used
// to project (lat, lon) into clip-space [-1, +1]^2. Matches
// AirspaceRenderer's projection so the terrain mesh aligns with
// airspaces and obstacles.
constexpr double kFrameMinLat = -35.0;
constexpr double kFrameMaxLat = -22.0;
constexpr double kFrameMinLon =  16.0;
constexpr double kFrameMaxLon =  33.0;
constexpr double kFrameLonSpan = kFrameMaxLon - kFrameMinLon;  // 17.0
constexpr double kFrameLatSpan = kFrameMaxLat - kFrameMinLat;  // 13.0

constexpr float clipX(double lon) noexcept {
    return static_cast<float>((lon - kFrameMinLon) / kFrameLonSpan * 2.0 - 1.0);
}
constexpr float clipY(double lat) noexcept {
    return static_cast<float>((lat - kFrameMinLat) / kFrameLatSpan * 2.0 - 1.0);
}

// Pick mesh density from camera.zoom.
constexpr std::uint32_t densityForZoom(double zoom) noexcept {
    if (zoom < 10.0) return 32;
    if (zoom < 13.0) return 64;
    return 128;
}

} // namespace

TerrainMesh::TerrainMesh() noexcept = default;

void TerrainMesh::reset() noexcept {
    nVerts_ = 0;
    nIndices_ = 0;
}

std::size_t TerrainMesh::build(const geo::Camera& cam,
                               const ElevationProvider& prov) noexcept {
    nVerts_ = 0;
    nIndices_ = 0;

    // Discover visible HGT tiles.
    std::array<TileKey, 32> keys{};
    std::size_t nKeys = 0;
    const auto bbox = cam.visibleBbox();
    prov.visibleTileKeys(bbox, keys, nKeys);
    if (nKeys == 0) return 0;

    const std::uint32_t density = densityForZoom(cam.zoom);
    const std::uint32_t nVertsPerTile = density * density;
    const std::uint32_t nQuadsPerTile = (density - 1) * (density - 1);
    const std::uint32_t nIndicesPerTile = nQuadsPerTile * 6;

    // Bounded loop: at most 32 visible tiles per the visibleTileKeys cap.
    for (std::uint32_t t = 0; t < nKeys; ++t) {
        if (nVerts_ + nVertsPerTile > kMaxVerts) break;  // safety cap
        const auto& key = keys[t];
        const double south = key.southLat;
        const double west  = key.westLon;
        const double north = south + 1.0;
        const double east  = west  + 1.0;

        // Build the (density × density) vertex grid for this tile.
        const std::size_t baseVert = nVerts_;
        for (std::uint32_t r = 0; r < density; ++r) {
            // Latitude: row 0 is at the NORTHERN edge (lat = north).
            const double lat = north - (static_cast<double>(r) /
                                        static_cast<double>(density - 1));
            for (std::uint32_t c = 0; c < density; ++c) {
                const double lon = west +
                    (static_cast<double>(c) /
                     static_cast<double>(density - 1));
                // Step 11 / C2: nearest-neighbour sample on the
                // pre-baked 128×128 downsample. O(1) per vertex
                // regardless of source-grid density — keeps zoom-13
                // frame budget at ~1 ms instead of ~200 ms.
                const double elev = prov.queryElevationFromDownsampled(lat, lon);
                Vertex& v = verts_[nVerts_++];
                v.clipX       = clipX(lon);
                v.clipY       = clipY(lat);
                v.elevMeters  = std::isnan(elev)
                                  ? -9999.0f
                                  : static_cast<float>(elev);
                v._pad        = 0.0f;
                v.tileId      = t;
            }
        }

        // Emit indices: (density-1)² quads × 6 indices/quad.
        for (std::uint32_t r = 0; r < density - 1; ++r) {
            for (std::uint32_t c = 0; c < density - 1; ++c) {
                const std::uint32_t v00 = static_cast<std::uint32_t>(baseVert) +
                                          r * density + c;
                const std::uint32_t v01 = v00 + 1;
                const std::uint32_t v10 = v00 + density;
                const std::uint32_t v11 = v10 + 1;
                indices_[nIndices_++] = v00;
                indices_[nIndices_++] = v10;
                indices_[nIndices_++] = v01;
                indices_[nIndices_++] = v01;
                indices_[nIndices_++] = v10;
                indices_[nIndices_++] = v11;
            }
        }
        (void)nIndicesPerTile;  // documented in header
    }

    return nIndices_;
}

} // namespace aviation::terrain
