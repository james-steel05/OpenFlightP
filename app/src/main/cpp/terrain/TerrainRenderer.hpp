// TerrainRenderer.hpp — per-frame terrain mesh draw (Step 11).
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Same pattern as geo::AirspaceRenderer (Step 9): the GL body is
// compiled out under AVIATION_HOST_BUILD so the host test harness
// can exercise the mesh-build path without a real GL context.
//
// Per-frame allocations are zero: the mesh is owned by the renderer
// and built in-place from the bound `ElevationProvider`.

#pragma once

#include <cstddef>
#include <cstdint>

#include "geo/Camera.hpp"
#include "terrain/ElevationProvider.hpp"
#include "terrain/TerrainMesh.hpp"

namespace aviation::terrain {

class TerrainRenderer {
public:
    TerrainRenderer() noexcept;
    ~TerrainRenderer() noexcept;

    TerrainRenderer(const TerrainRenderer&)            = delete;
    TerrainRenderer& operator=(const TerrainRenderer&) = delete;

    // Bind (do not own) the elevation provider. Call before drawFrame.
    void attach(ElevationProvider* prov) noexcept;

    // One-frame draw. Builds the mesh, uploads to GPU, draws.
    // Returns true on success. On host: returns true (no real GL,
    // but the mesh build runs and lastFrameOK_ is set).
    bool drawFrame(const geo::Camera& cam) noexcept;

    std::uint32_t loadedTileCount() const noexcept;
    bool          lastFrameOK()     const noexcept { return lastFrameOK_; }

private:
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlBuffers() noexcept;
#endif
    ElevationProvider* prov_              = nullptr;
    TerrainMesh        mesh_{};
    std::uint32_t      lastLoadedTileCount_ = 0;
    bool               lastFrameOK_         = false;
#if !defined(AVIATION_HOST_BUILD)
    std::uint32_t vaoId_         = 0;
    std::uint32_t vboId_         = 0;
    std::uint32_t eboId_         = 0;
    std::uint32_t progId_        = 0;
    std::int32_t  posAttrLoc_    = -2;
    std::int32_t  elevAttrLoc_   = -2;
    std::int32_t  tileIdAttrLoc_ = -2;
#endif
};

} // namespace aviation::terrain