// OwnshipRenderer.hpp — Step 12 (resumed)
//
// Renders the ownship position + heading on the moving map as a small
// white diamond with a black outline and a small black forward pip.
// Procedural mesh — no texture, no PNG. One glDrawArrays per frame.
//
// Per-frame zero allocations: the 21-vertex VBO is pre-built at
// `ensureGlBuffers()` time from the fixed `kVertCount` and `kFloatCount`
// constants below.
//
// The diamond rotates to face the aircraft's heading. In NORTH-UP mode
// the world is not rotated, so the diamond applies `-headingDeg` (the
// sign negation converts GL clip-space Y-up to screen-space Y-down). In
// HEADING-UP mode the world has been pre-rotated by `cam.headingOffsetRad`,
// so `drawFrame` subtracts that offset from the rotation so the diamond
// stays nose-up in screen coordinates.
//
// GL is gated behind `AVIATION_HOST_BUILD` so the host build links
// without <GLES3/gl3.h> — the GL body is compiled out and `drawFrame`
// returns false on host. The VBO contents and the rotation math are
// still testable on host via the public `vertexBuf_` member.

#pragma once

#include <array>
#include <cstdint>

#include "geo/Camera.hpp"
#include "geo/OwnshipStore.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

class OwnshipRenderer {
public:
    OwnshipRenderer() = default;

    OwnshipRenderer(const OwnshipRenderer&)            = delete;
    OwnshipRenderer& operator=(const OwnshipRenderer&) = delete;

    // ---- Sizing constants (px) -----------------------------------------

    // Half-width of the diamond in pixels. 14.0f -> 28 px wide at 1x.
    static constexpr float kHalfWidthPx   = 14.0f;

    // Half-thickness of the black outline in pixels. The outline is
    // four thin triangles offset outward by this amount on each edge.
    static constexpr float kOutlineHalfPx = 0.75f;

    // Forward pip as a fraction of the half-width. 0.25 -> pip is
    // ~3.5 px in unit-diamond space, scaled to 3.5 * kHalfWidthPx in
    // screen space.
    static constexpr float kPipFraction   = 0.25f;

    // ---- Role constants (per-vertex `a_role` attribute) -----------------

    // Each vertex is (x, y, role). Three named roles, with gaps so
    // accidental fractional values fall unambiguously into one bucket:
    //   role < 0.25 -> fill
    //   role > 0.25 && < 0.75 -> outline
    //   role > 0.75 -> pip
    static constexpr float kRoleFill    = 0.0f;
    static constexpr float kRoleOutline = 0.5f;
    static constexpr float kRolePip     = 1.0f;

    // ---- VBO layout -----------------------------------------------------

    // 21 vertices total:
    //   6 fill  (2 triangles)
    //   12 outline (4 degenerate-strip triangles, one per rhombus edge)
    //   3 pip   (1 triangle near the nose)
    // Each vertex: 2 floats (x, y) + 1 float (role) = 3 floats.
    static constexpr std::uint32_t kVertCount  = 21;
    static constexpr std::uint32_t kFloatCount = kVertCount * 3;

    // ---- Public surface -------------------------------------------------

    // Non-owning pointer. Renderer snapshots from store, never writes.
    void attach(const OwnshipStore* store) noexcept;
    void detach() noexcept;

    // Compile shader + upload VBO. No-op (returns true) under
    // AVIATION_HOST_BUILD so the host build can exercise the public
    // VBO buffer without a real GL context.
    bool ensureGlBuffers() noexcept;

    // Project ownship to screen via cam.worldToScreen. Skip if
    // off-screen or ownship invalid. Apply headingDeg minus
    // cam.headingOffsetRad so the diamond's nose faces the aircraft's
    // intrinsic heading regardless of NORTH-UP / HEADING-UP mode.
    // Returns true if a draw call was issued.
    bool drawFrame(const Camera& cam, const OwnshipState& ownship,
                   std::uint32_t viewportW, std::uint32_t viewportH) noexcept;

    // ---- Host-testable state -------------------------------------------

    // VBO contents in host-readable form. Populated by ensureGlBuffers()
    // and never modified afterward. Tests assert role distribution and
    // vertex coordinates against this buffer.
    std::array<float, kFloatCount> vertexBuf_{};

private:
    const OwnshipStore* store_ = nullptr;

#if !defined(AVIATION_HOST_BUILD)
    GLuint program_   = 0;
    GLuint vbo_       = 0;
    GLint  a_posLoc_  = -1;
    GLint  a_roleLoc_ = -1;
    GLint  u_screenPosLoc_   = -1;
    GLint  u_sizeLoc_        = -1;
    GLint  u_headingRadLoc_  = -1;
    GLint  u_fillColorLoc_   = -1;
    GLint  u_strokeColorLoc_ = -1;
#endif

    // Cached color uniforms (host-testable). Set once at
    // ensureGlBuffers() — fully opaque white fill, opaque black outline.
    float fillColor_[4]   = { 1.0f, 1.0f, 1.0f, 1.0f };
    float strokeColor_[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
};

static_assert(sizeof(OwnshipRenderer::vertexBuf_)
              == OwnshipRenderer::kFloatCount * sizeof(float),
              "vertexBuf_ must hold kFloatCount floats");

} // namespace aviation::geo
