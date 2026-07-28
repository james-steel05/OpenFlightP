// TileRenderer.hpp — batched GL draw composer for the visible-tile set
// (Step 8).
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)
//            requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Composes a single batched draw call for the tiles currently in view.
// On every frame, the visible-tile picker (Camera::visibleTiles) yields
// up to 16 keys; we ask the TileCache for a texture handle per key, and
// emit a single `glDrawElements(GL_TRIANGLES, 6*N, ...)` with N = number
// of visible tiles. The VAO/EBO/VBO are lazily created on the first
// successful frame (mirroring the `core::Renderer` pattern from Step 7
// Task 4) and torn down in the dtor.
//
// No allocations happen per frame: the local index buffer lives on the
// stack, the shader program is allocated once, and the texture handles
// are owned by the bound `TileCache` (which we do NOT own).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "geo/Camera.hpp"
#include "geo/TileCache.hpp"

namespace aviation::geo {

class TileRenderer {
public:
    TileRenderer() noexcept;
    ~TileRenderer() noexcept;

    TileRenderer(const TileRenderer&)            = delete;
    TileRenderer& operator=(const TileRenderer&) = delete;

    // Bind (but do NOT own) the cache. Call before drawFrame.
    void attach(TileCache* cache) noexcept;

    // Forget the cached GL handles (program, VAO, VBOs). Does NOT
    // call glDelete* — the EGL context that owns those handles is
    // about to be torn down by the framework, so the driver reclaims
    // them implicitly. The next ensureGlBuffers() call against the
    // re-created EGL context will re-upload from scratch because all
    // the cached handle integers are zero. Mirrors
    // OwnshipRenderer::detach() (Engine::shutdownGl).
    void detach() noexcept;

    // Compose the next frame. Returns true on success. The draw call
    // is one batched `glDrawElements(GL_TRIANGLES, 6*N, ...)` for the
    // visible tiles; per-frame allocations are zero.
    bool drawFrame(const Camera& cam) noexcept;

private:
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlBuffers() noexcept;
#endif
    TileCache*    cache_       = nullptr;
    std::uint32_t vaoId_      = 0;
    std::uint32_t vboId_      = 0;
    std::uint32_t eboId_      = 0;
    std::uint32_t progId_     = 0;
    std::int32_t  texUnitLoc_ = -1;  // u_tex uniform location (GLint on Android)
};

} // namespace aviation::geo
