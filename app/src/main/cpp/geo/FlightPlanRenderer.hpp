// FlightPlanRenderer.hpp — pink polyline + pink square markers
//                          (Phase 2 follow-up)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// One frame:
//   (1) Skip if no active plan, or plan has < 2 points (line needs
//       at least start + one other).
//   (2) Project every point through cam.worldToScreen.
//   (3) Walk consecutive pairs, draw a 3-px-wide line strip
//       (GL_LINES — 2 verts per segment, 2 floats per vert in
//       pixel space). Pre-allocated to (kMaxPointsPerPlan-1) * 2
//       vertices; the live count is `numSegments * 2`.
//   (4) For each point, draw a 14x14 px filled square centred on
//       the projected pixel. One batched draw call (kMaxPointsPerPlan
//       quads pre-allocated as triangle-strip, 4 verts per quad).
//
// The line vertex layout: 2 floats (sx, sy) per vertex, in pixel
// space. The vertex shader scales by 2/viewport and negates Y to
// reach NDC — same convention as the other overlay shaders.
//
// allocCount=0 contract: VBOs are pre-uploaded at ensureGlResources()
// and never re-uploaded; the live count is published via glDrawArrays
// (line) and glDrawArrays (squares). The fragment shader does all
// the per-pixel work (pink fill + 1-px white border for the squares
// is enough to make them readable over a dark tile).

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "geo/Camera.hpp"
#include "geo/FlightPlan.hpp"

namespace aviation::geo {

class FlightPlanStore;

class FlightPlanRenderer {
public:
    FlightPlanRenderer() noexcept;
    ~FlightPlanRenderer() noexcept;

    FlightPlanRenderer(const FlightPlanRenderer&)            = delete;
    FlightPlanRenderer& operator=(const FlightPlanRenderer&) = delete;

    // Non-owning pointer to the store. Set once at startup.
    void attach(FlightPlanStore* store) noexcept;

    // Compile shaders + upload VBOs. No-op under AVIATION_HOST_BUILD
    // (returns true so the host tests can drive the public surface).
    bool ensureGlResources() noexcept;

    // One-frame draw. No-op if no active plan, plan has < 2 points,
    // or the store isn't attached. Returns true if a draw call was
    // issued. Updates lastVisibleCount_ to the number of points
    // drawn so the JNI status overlay can read it.
    bool drawFrame(const Camera& camera) noexcept;

    // GL-thread-only. Read on the same thread that called drawFrame().
    std::uint32_t lastVisibleCount() const noexcept { return lastVisibleCount_; }

private:
#if !defined(AVIATION_HOST_BUILD)
    struct GlHandles {
        // Polyline program. 2 floats per vertex (sx, sy), line
        // width is a constant 3.0 in the fragment shader (the
        // built-in glLineWidth caps at 1.0 on most ES3 drivers so
        // we expand to quads instead — see drawLine).
        std::uint32_t lineProg  = 0;
        std::int32_t  linePosLoc = -2;

        // Square marker program. 2 floats per vertex (sx, sy).
        // Fragment shader produces a solid pink fill + 1-px white
        // ring at the quad edge.
        std::uint32_t squareProg   = 0;
        std::int32_t  squarePosLoc = -2;
        std::int32_t  squareSizeLoc = -2; // half-width in px

        std::uint32_t lineVbo   = 0;
        std::uint32_t squareVbo = 0;
    };

    // Build a quad for every point and draw in one batch. The
    // CPU side pre-fills the VBO with the projected pixel positions
    // and the per-quad offset; the fragment shader paints the
    // solid fill.
    void drawSquares(const Camera& camera,
                     const std::vector<FlightPlanPoint>& pts,
                     const std::vector<std::int32_t>& projSXY,
                     std::size_t numPoints) noexcept;

    // Same batched-quad trick as the squares, but the quad is
    // built per line segment and oriented along the segment
    // direction so it draws a constant-width pink line at any
    // angle. 2 verts per segment, 6 verts per segment in the
    // triangle-list VBO.
    void drawLine(const Camera& camera,
                  const std::vector<std::int32_t>& projSXY,
                  std::size_t numPoints) noexcept;

    GlHandles handles_{};
#endif

    FlightPlanStore*         store_            = nullptr;
    std::uint32_t            lastVisibleCount_ = 0;

    // Scratch buffers. Reserved to kMaxPointsPerPlan so the
    // hot path is allocation-free. `projSXY` holds the projected
    // pixel coords packed as (sx, sy) int32 pairs — one pair per
    // point.
    std::vector<std::int32_t> projSXY_;
    std::vector<float>        lineVerts_;
    std::vector<float>        squareVerts_;
};

} // namespace aviation::geo
