// ObstacleRenderer.hpp — per-frame obstacle overlay draw (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Same pattern as geo::AirspaceRenderer (Step 9): the GL body is
// compiled out under AVIATION_HOST_BUILD so the host test harness
// can exercise the zoom-cull + visible-count logic without a real
// GL context. The label atlas texture is uploaded lazily on the
// first successful frame.
//
// On every frame the renderer queries the bound ObstacleStore for the
// set of obstacles whose AABB intersects the visible region (bounded
// to `ObstacleStore::kMaxVisibleObstacles == 512`), then emits one
// colored "dot" draw per visible obstacle. When `camera.zoom >= 11`,
// each visible obstacle additionally renders its CAA_ID label (one
// textured quad per character) drawn 6 pixels above the dot in
// screen space.
//
// Per-frame allocations are zero: the visible-id buffer is owned by
// the renderer and reserved to kMaxVisibleObstacles in the ctor; the
// dot/label programs and the atlas texture are all owned by the
// renderer and lazily initialized on the first successful frame
// (see the private `ensureGlResources`).
//
// On host builds (`AVIATION_HOST_BUILD` defined) the GL body is
// compiled out; the per-frame draw path still runs the visibility
// query so `lastVisibleCount_` is meaningful to host tests, but the
// actual dot + label draw calls are skipped.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "geo/Camera.hpp"
#include "geo/ObstacleStore.hpp"
#include "geo/SdfAtlas5x7.hpp"

namespace aviation::geo {

class ObstacleRenderer {
public:
    ObstacleRenderer() noexcept;
    ~ObstacleRenderer() noexcept;

    ObstacleRenderer(const ObstacleRenderer&)            = delete;
    ObstacleRenderer& operator=(const ObstacleRenderer&) = delete;

    // Bind (do not own) the store. Call before drawFrame.
    void attach(ObstacleStore* store) noexcept;

    // Bind (do not own) the shared SDF label atlas. Same contract as
    // AerodromeRenderer::attachSdfAtlas / NavaidRenderer::attachSdfAtlas.
    void attachSdfAtlas(SdfAtlas5x7* atlas) noexcept;

    // Forget the cached GL handles (dot program/VAO/VBO + label
    // program/VAO/VBO). See TileRenderer::detach() — the EGL context
    // is about to die and glDelete* is unsafe. ObstacleRenderer keeps
    // its handles in a function-local static (one instance per Engine)
    // so detach() delegates to that static. ensureGlResources()'s
    // early-return at line 331 will then re-upload against the new
    // EGL context.
    void detach() noexcept;

    // One-frame draw. Returns true on success. On host: returns true
    // (no real GL, but the zoom-cull + cap logic runs and updates
    // lastVisibleCount_).
    bool drawFrame(const Camera& camera) noexcept;

    // GL-thread-only. Read on the same thread that called drawFrame().
    std::uint32_t lastVisibleCount() const noexcept { return lastVisibleCount_; }

    // Re-link dot + label programs and rebuild their VAOs/VBOs against
    // the current EGL context. Called by Engine::initGl on re-entry
    // after a context-loss cycle (shutdownGl detaches the cached
    // handles; this re-uploads them). Idempotent: early-returns when
    // the handles are still non-zero, so it is also safe to call on
    // first init.
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlResources() noexcept;
#endif

private:
#if !defined(AVIATION_HOST_BUILD)
    void drawDots(const Camera& camera, std::size_t n, bool debug) noexcept;
    void drawLabels(const Camera& camera, std::size_t n, bool debug) noexcept;
#endif

    ObstacleStore*       store_            = nullptr;
    SdfAtlas5x7*         sdfAtlas_         = nullptr;
    std::uint32_t        lastVisibleCount_ = 0;
    std::vector<std::uint32_t> ids_;      // reserved to kMaxVisibleObstacles
};

} // namespace aviation::geo