// AerodromeRenderer.hpp — per-frame aerodrome/helistop overlay draw
//                         (Phase 2 VFR chart styling + Phase 2
//                          follow-up SDF label path)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// One frame, three steps:
//   (1) Zoom-cull the overlay layer (skip below kZoomSkipOverlay).
//   (2) Query the Quadtree for visible facility ids.
//   (3) For each visible facility:
//         a) draw a procedural "tick-circle" symbol (40x40 px quad
//            with the entire blue-circle + black-ring + 4 ticks +
//            white-diagonal composite rendered in the fragment
//            shader — no per-vertex geometry branching).
//         b) draw the ICAO label (or Name if ICAO is empty) above
//            the symbol. The label path samples a pre-baked 256x256
//            SDF font atlas (256 KB VRAM) so the glyph edge is
//            antialiased in the fragment shader, not pixelated.
//            Phase 2 follow-up: replaces the procedural-glyph label
//            path (which used a uint[7] uniform per character and
//            the packGlyphForShader bit-reversal bridge).
//
// The two passes share no per-frame VBO data; each has its own pre-
// allocated VBO that gets re-uploaded via glBufferSubData. allocCount
// in the render loop is zero: id buffers are reserved in the ctor,
// GL handles are lazy + idempotent on the GL thread.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "geo/AerodromeStore.hpp"
#include "geo/Camera.hpp"
#include "geo/SdfAtlas5x7.hpp"

namespace aviation::geo {

class AerodromeRenderer {
public:
    AerodromeRenderer() noexcept;
    ~AerodromeRenderer() noexcept;

    AerodromeRenderer(const AerodromeRenderer&)            = delete;
    AerodromeRenderer& operator=(const AerodromeRenderer&) = delete;

    // Bind (do not own) the store. Call before drawFrame.
    void attach(AerodromeStore* store) noexcept;

    // Bind (do not own) the SDF atlas used by the label path. The
    // atlas is shared across all renderers — Engine's GlState owns
    // the bytes + the GL texture, and the renderer just binds it
    // per-frame. Null is safe (label path becomes a no-op).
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

    // Re-link symbol + label programs and rebuild their VAOs/VBOs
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
        // Procedural tick-circle symbol program.
        std::uint32_t symProg      = 0;
        std::int32_t  symPosLoc    = -2;
        std::int32_t  symCornerLoc = -2;
        // Per-record colour uniform: replaced u_blue's hard-coded
        // upload so the renderer can pick the body colour per
        // record. AD draws blue, HP draws green — the draw path
        // calls aerodromeColor(rec.type) once per record.
        std::int32_t  symColorLoc  = -2;
        // Per-record "show H" flag uniform. 0.0 for AD (no
        // letter), 1.0 for HP (procedural H glyph inside the
        // circle). Set once per record draw.
        std::int32_t  symShowHLoc  = -2;

        // SDF-sampling label program. The glyph index is encoded as
        // a 2D UV offset into the 16x16 atlas cell grid (so a single
        // 4-float attribute set per vertex covers both the local
        // cell UV and the per-character atlas offset). The fragment
        // shader samples the SDF texture, uses R (0/255) for the
        // inside/outside sign, and A (0..255) for the chamfer
        // distance magnitude to produce a smooth antialiased edge.
        std::uint32_t labelProg     = 0;
        std::int32_t  labelPosLoc   = -2;
        std::int32_t  labelLocalLoc = -2;  // local cell UV [0,1]^2
        std::int32_t  labelUvOffLoc = -2;  // per-character atlas offset
        std::int32_t  labelSampLoc  = -2;  // sampler2D u_sdf

        std::uint32_t symVao   = 0;
        std::uint32_t symVbo   = 0;
        std::uint32_t labelVao = 0;
        std::uint32_t labelVbo = 0;
    };

    void drawSymbols(const Camera& camera,
                     const std::vector<std::uint32_t>& ids, bool debug) noexcept;
    void drawLabels (const Camera& camera,
                     const std::vector<std::uint32_t>& ids, bool debug) noexcept;

    GlHandles handles_{};
#endif

    AerodromeStore*             store_            = nullptr;
    SdfAtlas5x7*                sdfAtlas_         = nullptr;
    std::uint32_t               lastVisibleCount_ = 0;
    std::vector<std::uint32_t>  adIds_;   // reserved to kMaxVisibleAerodromes
};

} // namespace aviation::geo
