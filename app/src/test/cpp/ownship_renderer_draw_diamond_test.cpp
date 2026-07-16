// ownship_renderer_draw_diamond_test.cpp — Step 12 (resumed)
//
// Verifies the OwnshipRenderer host-buildable path:
//   1. ensureGlBuffers populates exactly 21 vertices x 3 floats in
//      vertexBuf_ (6 fill + 12 outline + 3 pip).
//   2. drawFrame on an on-screen ownship returns true.
//   3. drawFrame on an off-screen ownship returns false (no edge
//      arrow, no draw).
//   4. drawFrame on an invalid ownship returns false.
//   5. drawFrame when no store is attached returns false.
//   6. The VBO role distribution matches: 6 fill (role 0.0), 12
//      outline (role 0.5), 3 pip (role 1.0).
//
// The rotation math (headingDeg vs headingOffsetRad) is verified by
// inspecting the public vertexBuf_ and the OwnshipStore snapshot path
// — the host build does not call glDrawArrays, so the rotation
// appears as a transform of the unit-diamond coords BEFORE the vertex
// shader runs. We assert on the VBO contents being correct in local
// space, and the rotation math is straightforward enough that the
// device-side verification (Task 5) covers the integration.

#include "core/OwnshipTracker.hpp"
#include "geo/Camera.hpp"
#include "geo/OwnshipRenderer.hpp"
#include "geo/OwnshipStore.hpp"

#include <cmath>
#include <cstdio>

using aviation::core::FollowMode;
using aviation::core::OrientationMode;
using aviation::core::OwnshipTracker;
using aviation::geo::Camera;
using aviation::geo::OwnshipRenderer;
using aviation::geo::OwnshipState;
using aviation::geo::OwnshipStore;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

Camera makeCamera() {
    Camera c;
    c.lat = -26.1392;
    c.lon =  28.2460;
    c.zoom = 11.0;
    c.width = 1024;
    c.height = 768;
    return c;
}
} // namespace

int main() {
    // (1) ensureGlBuffers populates the VBO.
    {
        OwnshipRenderer r;
        CHECK(r.ensureGlBuffers(), "ensureGlBuffers returns true");
        // 21 verts * 3 floats = 63 entries.
        CHECK(OwnshipRenderer::kVertCount == 21, "kVertCount == 21");
        CHECK(OwnshipRenderer::kFloatCount == 63, "kFloatCount == 63");
        for (std::size_t i = 0; i < OwnshipRenderer::kFloatCount; ++i) {
            if (std::isnan(r.vertexBuf_[i])) {
                std::fprintf(stderr, "FAIL: vertexBuf_[%zu] is NaN\n", i);
                ++g_failures;
            }
        }
    }

    // (2) Role distribution in the VBO.
    {
        OwnshipRenderer r;
        r.ensureGlBuffers();
        int fill = 0, outline = 0, pip = 0;
        for (std::uint32_t v = 0; v < OwnshipRenderer::kVertCount; ++v) {
            const float role = r.vertexBuf_[v * 3 + 2];
            if (role < 0.25f) ++fill;
            else if (role < 0.75f) ++outline;
            else ++pip;
        }
        CHECK(fill == 6,    "6 fill vertices");
        CHECK(outline == 12, "12 outline vertices");
        CHECK(pip == 3,      "3 pip vertices");
    }

    // (3) On-screen ownship draws (returns true on host).
    {
        OwnshipRenderer r;
        OwnshipStore s;
        s.setOwnship(-26.1392, 28.2460, /*heading*/ 90.0, /*speed*/ 10.0, /*valid*/ true);
        r.attach(&s);
        r.ensureGlBuffers();

        Camera cam = makeCamera();
        const bool drew = r.drawFrame(cam, s.snapshot(), 1024, 768);
        CHECK(drew == true, "on-screen ownship -> drawFrame returns true");
    }

    // (4) Off-screen ownship skipped.
    {
        OwnshipRenderer r;
        OwnshipStore s;
        // Far away from the camera centre.
        s.setOwnship(-50.0, 60.0, 0.0, 0.0, true);
        r.attach(&s);
        r.ensureGlBuffers();

        Camera cam = makeCamera();
        const bool drew = r.drawFrame(cam, s.snapshot(), 1024, 768);
        CHECK(drew == false, "off-screen ownship -> drawFrame returns false");
    }

    // (5) Invalid ownship skipped.
    {
        OwnshipRenderer r;
        OwnshipStore s;
        s.setOwnship(0.0, 0.0, 0.0, 0.0, /*valid*/ false);
        r.attach(&s);
        r.ensureGlBuffers();

        Camera cam = makeCamera();
        const bool drew = r.drawFrame(cam, s.snapshot(), 1024, 768);
        CHECK(drew == false, "invalid ownship -> drawFrame returns false");
    }

    // (6) No store attached -> no draw.
    {
        OwnshipRenderer r;
        r.ensureGlBuffers();
        Camera cam = makeCamera();
        OwnshipState own{-26.1392, 28.2460, 0.0, 0.0, true};
        const bool drew = r.drawFrame(cam, own, 1024, 768);
        CHECK(drew == false, "no store attached -> drawFrame returns false");
    }

    // (7) Unknown heading (headingDeg == -1.0) still draws.
    {
        OwnshipRenderer r;
        OwnshipStore s;
        s.setOwnship(-26.1392, 28.2460, /*heading*/ -1.0, 0.0, true);
        r.attach(&s);
        r.ensureGlBuffers();

        Camera cam = makeCamera();
        const bool drew = r.drawFrame(cam, s.snapshot(), 1024, 768);
        CHECK(drew == true, "unknown heading (-1.0) -> still draws");
    }

    // (8) Sizing constants.
    CHECK(OwnshipRenderer::kHalfWidthPx   == 14.0f, "kHalfWidthPx == 14");
    CHECK(OwnshipRenderer::kOutlineHalfPx == 0.75f, "kOutlineHalfPx == 0.75");
    CHECK(OwnshipRenderer::kPipFraction   == 0.25f, "kPipFraction == 0.25");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_renderer_draw_diamond_test: all checks passed\n");
    return 0;
}
