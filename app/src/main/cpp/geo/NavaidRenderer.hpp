// NavaidRenderer.hpp — per-frame VOR/DME/NDB compass-rose overlay draw
//                       (Phase E)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// One frame, three steps (mirrors AerodromeRenderer's pattern):
//   (1) Zoom-cull the overlay layer (skip below kZoomSkipNavaids).
//   (2) Query the Quadtree for visible navaid ids.
//   (3) For each visible navaid:
//         a) draw a procedural "compass rose" symbol — dark-blue
//            outer ring with 36 tick marks (every 10°), an inner
//            white disc, and a centre hexagon-and-dot for VOR/DME
//            types (filled dot for NDB). All on one 80x80 px quad
//            rendered by the fragment shader.
//         b) draw the Identifier label (e.g. "JSV") above the
//            symbol using the shared SdfAtlas5x7 + the same SDF
//            shader the aerodrome renderer uses.
//
// The two passes share no per-frame VBO data; each has its own
// pre-allocated VBO re-uploaded via glBufferSubData. allocCount in
// the render loop is zero: id buffers are reserved in the ctor, GL
// handles are lazy + idempotent on the GL thread.
//
// The label shader source is duplicated from AerodromeRenderer
// (KEEP IN SYNC). The duplication is intentional until a future
// refactor lifts the label shader to a shared header — see
// peaceful-tumbling-badger.md plan, "Reuse note" in the renderer
// section.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "geo/Camera.hpp"
#include "geo/NavaidStore.hpp"
#include "geo/SdfAtlas5x7.hpp"

namespace aviation::geo {

class NavaidRenderer {
public:
    NavaidRenderer() noexcept;
    ~NavaidRenderer() noexcept;

    NavaidRenderer(const NavaidRenderer&)            = delete;
    NavaidRenderer& operator=(const NavaidRenderer&) = delete;

    // Bind (do not own) the store. Call before drawFrame.
    void attach(NavaidStore* store) noexcept;

    // Bind (do not own) the SDF atlas used by the label path. See
    // AerodromeRenderer::attachSdfAtlas for the same contract.
    void attachSdfAtlas(SdfAtlas5x7* atlas) noexcept;

    // Forget the cached GL handles (sym program/VAO/VBO + label
    // program/VAO/VBO). See TileRenderer::detach() — the EGL context
    // is about to die and glDelete* is unsafe. ensureGlResources()'s
    // early-return (which checks these integers) will then re-upload
    // against the new EGL context.
    void detach() noexcept;

    // One-frame draw. Returns true on success. On host: returns true
    // (no real GL, but the zoom-cull + visible-count path runs and
    // updates lastVisibleCount_).
    bool drawFrame(const Camera& camera) noexcept;

    // GL-thread-only. Read on the same thread that called drawFrame().
    std::uint32_t lastVisibleCount() const noexcept { return lastVisibleCount_; }

    // Re-link rose + label programs and rebuild their VAOs/VBOs
    // against the current EGL context. Called by Engine::initGl on
    // re-entry after a context-loss cycle (shutdownGl detaches the
    // cached handles; this re-uploads them). Idempotent: early-returns
    // when the handles are still non-zero, so it is also safe to call
    // on first init.
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlResources() noexcept;
#endif

private:
#if !defined(AVIATION_HOST_BUILD)
    struct GlHandles {
        // Procedural compass-rose symbol program.
        std::uint32_t symProg      = 0;
        std::int32_t  symPosLoc    = -2;
        std::int32_t  symCornerLoc = -2;
        std::int32_t  symTypeLoc   = -2;  // 0=VOR/DME, 1=NDB

        // SDF-sampling label program. Identical attribute layout
        // to the aerodrome label path. See AerodromeRenderer's
        // kLabelFragmentSrc for the contract.
        std::uint32_t labelProg     = 0;
        std::int32_t  labelPosLoc   = -2;
        std::int32_t  labelLocalLoc = -2;
        std::int32_t  labelUvOffLoc = -2;
        std::int32_t  labelSampLoc  = -2;

        std::uint32_t symVao   = 0;
        std::uint32_t symVbo   = 0;
        std::uint32_t labelVao = 0;
        std::uint32_t labelVbo = 0;
    };

    void drawRose  (const Camera& camera,
                    const std::vector<std::uint32_t>& ids, bool debug) noexcept;
    void drawLabels(const Camera& camera,
                    const std::vector<std::uint32_t>& ids, bool debug) noexcept;

    GlHandles handles_{};
#endif

    NavaidStore*              store_            = nullptr;
    SdfAtlas5x7*              sdfAtlas_         = nullptr;
    std::uint32_t             lastVisibleCount_ = 0;
    std::vector<std::uint32_t> navaidIds_;  // reserved to kMaxVisibleNavaids
};

} // namespace aviation::geo
