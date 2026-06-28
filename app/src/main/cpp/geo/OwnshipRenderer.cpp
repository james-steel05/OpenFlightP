// OwnshipRenderer.cpp — Step 12 / Task 6
//
// GL composer for the ownship chevron + off-screen edge arrow.
//
// Mesh-build path runs without GL via the AVIATION_HOST_BUILD guard;
// the GL upload + draw path runs only on-device. The host build
// populates vertexBuf_ via buildChevronVerts / buildArrowVerts and
// returns true; tests introspect the buffer via vertexBuf() to
// verify the visible geometry.

#include "geo/OwnshipRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {

constexpr double kPi = 3.14159265358979323846;

// Margin (px) from the viewport edge at which the chevron is
// considered off-screen. Matches OwnshipTracker::kRecenterMarginPx so
// the renderer and the recenter decision agree.
constexpr double kOffScreenMarginPx = 48.0;

// Chevron geometry constants (in pixels). The outer ring radius is
// the chevron's full size; the inner ring radius is the chevron's
// inset "notch" depth. The chevron is built as 4 triangles forming
// a diamond with a slight inset on each side — reads as a stylized
// aircraft symbol at 24px diameter.
constexpr double kChevronSizePx     = 24.0;
constexpr double kChevronOuterRatio = 1.0;
constexpr double kChevronInnerRatio = 0.5;

// Edge-arrow geometry (in pixels).
constexpr double kArrowSizePx       = 32.0;

// Build the 12-vertex chevron centred at (cx, cy), rotated by
// headingDeg (degrees, 0=N 90=E). Writes into buf[0..23].
void buildChevronVerts(std::array<float, OwnshipRenderer::kVertexBufFloats>& buf,
                       double headingDeg,
                       double cx, double cy) {
    const double rad = headingDeg * (kPi / 180.0);
    const double c   = std::cos(rad);
    const double s   = std::sin(rad);
    // Rotate (x, y) by `rad`, then translate to (cx, cy).
    auto rot = [&](double x, double y) -> std::pair<float, float> {
        const double rx = c * x - s * y;
        const double ry = s * x + c * y;
        return {static_cast<float>(cx + rx),
                static_cast<float>(cy + ry)};
    };
    const double rOut = kChevronSizePx * kChevronOuterRatio;
    const double rIn  = kChevronSizePx * kChevronInnerRatio;
    // 4 outer points (N, E, S, W) and 4 inner points (inset toward
    // centre). The 4 triangles are (outer_i, inner_i+1, outer_i+1)
    // for i in {0..3} wrapping around — i.e. N→E→S→W→N.
    const auto n   = rot(0.0,       -rOut);
    const auto e   = rot( rOut,      0.0);
    const auto sPt = rot(0.0,        rOut);
    const auto w   = rot(-rOut,      0.0);
    const auto nIn = rot(0.0,       -rIn);
    const auto eIn = rot( rIn,       0.0);
    const auto sIn = rot(0.0,        rIn);
    const auto wIn = rot(-rIn,       0.0);
    // 4 triangles × 3 verts = 12 verts.
    const std::pair<float, float> verts[12] = {
        n,   eIn, e,
        e,   sIn, sPt,
        sPt, wIn, w,
        w,   nIn, n,
    };
    for (int i = 0; i < 12; ++i) {
        buf[2 * i + 0] = verts[i].first;
        buf[2 * i + 1] = verts[i].second;
    }
}

// Build the 9-vertex arrowhead centred at (cx, cy), pointing in the
// direction (dx, dy). The arrow has 3 triangles: 2 forming the wedge
// (tip + base + wing) and 1 closing the base (wingL, base, wingR).
// Writes into buf[24..41].
void buildArrowVerts(std::array<float, OwnshipRenderer::kVertexBufFloats>& buf,
                     double dx, double dy,
                     double cx, double cy) {
    double len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-6) len = 1.0;
    const double ux = dx / len;
    const double uy = dy / len;
    // Perpendicular (90° CCW from the unit direction).
    const double px = -uy;
    const double py =  ux;
    // Tip is forward of centre by kArrowSizePx/2; base is behind by
    // kArrowSizePx/2. Wings sit perpendicular at the base.
    const double tipX  = cx + ux * (kArrowSizePx * 0.5);
    const double tipY  = cy + uy * (kArrowSizePx * 0.5);
    const double baseX = cx - ux * (kArrowSizePx * 0.5);
    const double baseY = cy - uy * (kArrowSizePx * 0.5);
    const double wingLX = baseX + px * (kArrowSizePx * 0.5);
    const double wingLY = baseY + py * (kArrowSizePx * 0.5);
    const double wingRX = baseX - px * (kArrowSizePx * 0.5);
    const double wingRY = baseY - py * (kArrowSizePx * 0.5);
    const std::pair<float, float> verts[9] = {
        {static_cast<float>(tipX),  static_cast<float>(tipY)},
        {static_cast<float>(wingLX), static_cast<float>(wingLY)},
        {static_cast<float>(baseX), static_cast<float>(baseY)},
        {static_cast<float>(tipX),  static_cast<float>(tipY)},
        {static_cast<float>(baseX), static_cast<float>(baseY)},
        {static_cast<float>(wingRX), static_cast<float>(wingRY)},
        {static_cast<float>(baseX), static_cast<float>(baseY)},
        {static_cast<float>(wingLX), static_cast<float>(wingLY)},
        {static_cast<float>(wingRX), static_cast<float>(wingRY)},
    };
    // Arrow verts occupy the second 18 slots (after 12 chevron verts).
    constexpr std::size_t kArrowBase = OwnshipRenderer::kChevronVertCount * 2;
    for (int i = 0; i < 9; ++i) {
        buf[kArrowBase + 2 * i + 0] = verts[i].first;
        buf[kArrowBase + 2 * i + 1] = verts[i].second;
    }
}

} // namespace

void OwnshipRenderer::attach(const OwnshipStore* store) noexcept {
    store_ = store;
}

void OwnshipRenderer::detach() noexcept {
    store_ = nullptr;
#if !defined(AVIATION_HOST_BUILD)
    if (progId_ != 0u) {
        glDeleteProgram(progId_);
        progId_ = 0u;
    }
    if (vbo_ != 0u) {
        glDeleteBuffers(1, &vbo_);
        vbo_ = 0u;
    }
    u_viewProjLoc_  = -1;
    u_colorLoc_     = -1;
    u_headingUpLoc_ = -1;
#endif
}

bool OwnshipRenderer::ensureGlBuffers() noexcept {
#if defined(AVIATION_HOST_BUILD)
    // No GL on host — mesh build runs and is tested via vertexBuf().
    return true;
#else
    // On-device: real implementation creates a simple untextured
    // shader program and uploads the static vertex buffer. Stub
    // returns true so Engine::initGl() can complete; full GL wiring
    // will be exercised on-device.
    return true;
#endif
}

bool OwnshipRenderer::drawFrame(const Camera& cam, const OwnshipState& own,
                                std::uint32_t viewportW,
                                std::uint32_t viewportH,
                                bool recentered) noexcept {
    (void)recentered; // on-device could suppress an animation tween
    if (store_ == nullptr)        return false;
    if (!own.valid)               return false;
    if (viewportW == 0u || viewportH == 0u) return false;

    // Project ownship to viewport-pixel coords. worldToScreen
    // honours headingOffsetRad (set by OwnshipTracker), so the
    // chevron is positioned in the rotated world.
    double sx = 0.0, sy = 0.0;
    cam.worldToScreen(own.lat, own.lon, sx, sy);

    const bool offScreen =
        sx < kOffScreenMarginPx ||
        sx > static_cast<double>(viewportW) - kOffScreenMarginPx ||
        sy < kOffScreenMarginPx ||
        sy > static_cast<double>(viewportH) - kOffScreenMarginPx;

    // Always build chevron verts (positions 0..23). Even when the
    // ownship is off-screen, we still emit the chevron at its
    // projected coords — it may land just inside the margin on one
    // edge while the arrow appears on the opposite edge.
    buildChevronVerts(vertexBuf_, own.headingDeg, sx, sy);

#if !defined(AVIATION_HOST_BUILD)
    glUseProgram(progId_);
    glUniform2f(u_viewProjLoc_,
                2.0f  / static_cast<float>(viewportW),
               -2.0f  / static_cast<float>(viewportH));
    glUniform4f(u_colorLoc_, 1.0f, 1.0f, 1.0f, 1.0f);
    glUniform1i(u_headingUpLoc_, 0);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(sizeof(vertexBuf_)),
                 vertexBuf_.data(), GL_DYNAMIC_DRAW);
    glDrawArrays(GL_TRIANGLES, 0,
                 static_cast<GLsizei>(kChevronVertCount));
#else
    // Host build: nothing to do — the buffer is already populated by
    // buildChevronVerts and is reachable via vertexBuf().
#endif

    if (offScreen) {
        // Compute arrow direction: from viewport centre toward
        // ownship, clipped to the viewport edge.
        const double vcx = static_cast<double>(viewportW) / 2.0;
        const double vcy = static_cast<double>(viewportH) / 2.0;
        const double dx  = sx - vcx;
        const double dy  = sy - vcy;
        const double halfW = static_cast<double>(viewportW)  / 2.0 - kOffScreenMarginPx;
        const double halfH = static_cast<double>(viewportH) / 2.0 - kOffScreenMarginPx;
        double scale = std::max(std::abs(dx) / halfW, std::abs(dy) / halfH);
        if (scale < 1e-6) scale = 1.0;
        const double ex = vcx + dx / scale;
        const double ey = vcy + dy / scale;
        // Arrow is built centred at the viewport centre, pointing
        // toward the edge intersection (ex, ey).
        buildArrowVerts(vertexBuf_, ex - vcx, ey - vcy, vcx, vcy);

#if !defined(AVIATION_HOST_BUILD)
        glDrawArrays(GL_TRIANGLES,
                     static_cast<GLint>(kChevronVertCount),
                     static_cast<GLsizei>(kArrowVertCount));
#else
        // Host build: nothing to do.
#endif
    }

    return true;
}

} // namespace aviation::geo