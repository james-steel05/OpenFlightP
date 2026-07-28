// OwnshipRenderer.hpp — Step 12 (resumed, textured)
//
// Renders the ownship position + heading on the moving map as a
// textured quad sampled from a pre-loaded PNG icon. The geometry
// is a single static quad (4 verts, GL_TRIANGLE_STRIP) — the only
// per-frame work is two uniform updates (u_screenPos, u_headingRad)
// and one glDrawArrays. The 48x48 px on-screen size is enforced by
// the vertex shader's scale of the unit quad by kHalfWidthPx (24 px
// half-width = 48 px total).
//
// Coordinate convention (same as the previous rhombus):
//   * The VBO is in unit-quad local space with vertices in [-1, +1]
//     and Y-down. The local +Y axis points DOWN (so a positive
//     rotation in this convention is a CW visual rotation in pixel
//     space, which is the "north = up, east = right" map convention).
//   * `u_screenPos` and the scaled rotation are added in pixel space
//     (origin top-left, Y down).
//   * The vertex shader converts pixel space to NDC at the end,
//     negating Y because pixel Y is down and NDC Y is up.
//
// Rotation: the icon's "nose" should be at the +Y end of the local
// quad (i.e. the v_local=+1 edge), so a heading of 0 (north) draws
// the icon with the nose pointing to the top of the screen. The
// vertex shader applies the rotation directly; the C++ side computes
// `headingRad = (ownshipDeg - worldDeg) * π/180` so the icon stays
// axis-aligned with the aircraft regardless of NorthUp/HeadingUp.
//
// allocCount=0 contract: the 4-vert VBO is pre-uploaded at
// `ensureGlBuffers()` and never re-uploaded. The texture is owned
// by the OwnshipIconAtlas and uploaded lazily on the first frame.
// `drawFrame` does no heap traffic.

#pragma once

#include <cstdint>

#include "geo/Camera.hpp"
#include "geo/OwnshipStore.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

class OwnshipIconAtlas;

class OwnshipRenderer {
public:
    OwnshipRenderer() = default;

    OwnshipRenderer(const OwnshipRenderer&)            = delete;
    OwnshipRenderer& operator=(const OwnshipRenderer&) = delete;

    // ---- Sizing constants (px) -----------------------------------------

    // Half-width of the icon in pixels. 24.0f -> 48 px wide at 1x.
    // The icon is rendered as a 48x48 px texture-mapped quad, so the
    // on-screen footprint is constant regardless of map zoom level.
    static constexpr float kHalfWidthPx = 24.0f;

    // ---- VBO layout -----------------------------------------------------

    // 4 vertices (a quad), 4 floats per vertex: (x, y, u, v).
    // Local +Y is DOWN (matches the rhombus convention). The icon's
    // nose is at v_local.y = +1 (the +Y edge of the quad), so the
    // v-uv mapping is (0, 0) at the bottom-left of the icon and
    // (1, 1) at the top-right of the icon. PngDecoder's
    // decode returns pixels in row-major top-to-bottom order, so
    // the v-uv is inverted relative to GL's (0, 0) = bottom-left
    // UV convention: v = 0 maps to the BOTTOM of the texture (i.e.
    // the LAST decoded row), v = 1 maps to the TOP (the FIRST
    // decoded row). This way the icon is right-side up on screen
    // without needing a Y-flip in the shader.
    static constexpr std::uint32_t kVertCount  = 4;
    static constexpr std::uint32_t kFloatCount = kVertCount * 4;

    // ---- Public surface -------------------------------------------------

    // Non-owning pointer to the ownship store. Renderer snapshots
    // from store, never writes.
    void attach(const OwnshipStore* store) noexcept;
    void detach() noexcept;

    // Non-owning pointer to the icon texture atlas. Must be set
    // before drawFrame() will produce pixels. The atlas may be
    // loaded before or after ensureGlBuffers() — the draw path
    // skips until both are ready.
    void attachIconAtlas(OwnshipIconAtlas* atlas) noexcept;

    // Compile shader + upload VBO. No-op (returns true) under
    // AVIATION_HOST_BUILD so the host build can exercise the public
    // VBO buffer without a real GL context.
    bool ensureGlBuffers() noexcept;

    // Project ownship to screen via cam.worldToScreen. Skip if
    // off-screen, ownship invalid, icon atlas missing, or texture
    // not yet uploaded. Apply (ownshipDeg - worldDeg) * π/180 so
    // the icon's nose faces the aircraft's intrinsic heading
    // regardless of NorthUp / HeadingUp mode. Returns true if a
    // draw call was issued.
    bool drawFrame(const Camera& cam, const OwnshipState& ownship,
                   std::uint32_t viewportW, std::uint32_t viewportH) noexcept;

    // ---- Host-testable state -------------------------------------------

    // VBO contents in host-readable form. Populated by ensureGlBuffers()
    // and never modified afterward. Tests assert the (x, y, u, v)
    // layout against this buffer.
    float vertexBuf_[kFloatCount] = {};

private:
    const OwnshipStore*  store_    = nullptr;
    OwnshipIconAtlas*    iconAtlas_ = nullptr;

#if !defined(AVIATION_HOST_BUILD)
    GLuint program_ = 0;
    GLuint vbo_     = 0;
    GLint  a_posLoc_    = -1;
    GLint  a_uvLoc_     = -1;
    GLint  u_screenPosLoc_   = -1;
    GLint  u_viewportLoc_    = -1;
    GLint  u_sizeLoc_        = -1;
    GLint  u_headingRadLoc_  = -1;
    GLint  u_texLoc_         = -1;
#endif
};

static_assert(sizeof(OwnshipRenderer::vertexBuf_)
              == OwnshipRenderer::kFloatCount * sizeof(float),
              "vertexBuf_ must hold kFloatCount floats");

} // namespace aviation::geo
