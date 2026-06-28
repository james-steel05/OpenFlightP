// ownship_renderer_draw_chevron_test.cpp — Step 12 / Task 6
//
// Verifies OwnshipRenderer::drawFrame writes a 12-vertex chevron into
// vertexBuf() when the ownship projects inside the viewport. The
// chevron must:
//   - be centred at the projected screen position of (own.lat, own.lon)
//   - be rotated by the ownship heading (headingDeg=90 puts the tip
//     at the east vertex)
//   - have an outer extent of ~kChevronSizePx and inner extent of
//     ~kChevronSizePx * kChevronInnerRatio.
//
// Uses the project's CHECK macro + g_failures pattern (matches
// camera_projection_test.cpp). NOT doctest.

#include "geo/Camera.hpp"
#include "geo/OwnshipRenderer.hpp"
#include "geo/OwnshipStore.hpp"

#include <cmath>
#include <cstdio>

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

namespace aviation::geo {
// Helper to read a 2D vertex (pair of floats) at slot `i` from the
// 42-float vertex buffer.
inline std::pair<float, float> vertAt(const float* buf, int i) {
    return {buf[2 * i + 0], buf[2 * i + 1]};
}
} // namespace aviation::geo

int main() {
    using aviation::geo::Camera;
    using aviation::geo::OwnshipRenderer;
    using aviation::geo::OwnshipState;
    using aviation::geo::OwnshipStore;
    using aviation::geo::vertAt;

    constexpr std::uint32_t kVpW = 1024;
    constexpr std::uint32_t kVpH = 768;

    // -------------------------------------------------------------------
    // Case 1 — ownship at camera centre projects to ~viewport centre,
    // headingDeg=0 (north up). The chevron's 12 verts should form a
    // 4-vertex-rotated-90° diamond shape centred at (sx, sy) where
    // sx≈512, sy≈384.
    // -------------------------------------------------------------------
    {
        OwnshipStore store;
        store.setOwnship(-26.1392, 28.2460, 0.0, 10.0, true);
        OwnshipRenderer r;
        r.attach(&store);
        r.ensureGlBuffers();
        Camera cam;
        cam.lat  = -26.1392;
        cam.lon  = 28.2460;
        cam.zoom = 11.0;
        cam.width  = kVpW;
        cam.height = kVpH;
        const bool ok = r.drawFrame(cam, store.snapshot(), kVpW, kVpH, false);
        CHECK(ok == true, "drawFrame returns true when store attached + ownship valid");

        const float* buf = r.vertexBuf();

        // Project ownship to expected screen pos.
        double sx = 0.0, sy = 0.0;
        cam.worldToScreen(-26.1392, 28.2460, sx, sy);
        // The projected position should be near the viewport centre.
        CHECK(std::fabs(sx - 512.0) < 10.0, "ownship at camera centre projects to ~512 px");
        CHECK(std::fabs(sy - 384.0) < 10.0, "ownship at camera centre projects to ~384 px");

        // Centroid of first 12 verts must be within 1 px of projected pos.
        double cx = 0.0, cy = 0.0;
        for (int i = 0; i < 12; ++i) {
            cx += buf[2 * i + 0];
            cy += buf[2 * i + 1];
        }
        cx /= 12.0;
        cy /= 12.0;
        CHECK(std::fabs(cx - sx) < 1.0, "chevron centroid x within 1 px of projected sx");
        CHECK(std::fabs(cy - sy) < 1.0, "chevron centroid y within 1 px of projected sy");

        // Outer extent: max(|v - centre|) over the 12 verts should be
        // ~kChevronSizePx (24 px). Allow a generous tolerance because
        // the chevron's 4 outer points + 4 inner points don't all sit
        // at rOut — some are at rIn=12.
        double maxR = 0.0, minR = 1e9;
        for (int i = 0; i < 12; ++i) {
            const double dx = static_cast<double>(buf[2 * i + 0]) - cx;
            const double dy = static_cast<double>(buf[2 * i + 1]) - cy;
            const double r  = std::sqrt(dx * dx + dy * dy);
            if (r > maxR) maxR = r;
            if (r < minR) minR = r;
        }
        CHECK(maxR > 20.0 && maxR < 28.0,
              "chevron outer extent ~24 px (4 outer points)");
        CHECK(minR > 6.0 && minR < 14.0,
              "chevron inner extent ~12 px (4 inner points)");
    }

    // -------------------------------------------------------------------
    // Case 2 — headingDeg=90° rotates the chevron by 90° CW. The
    // "north" vertex (originally above centre) should now be east of
    // centre, i.e. its x should be greater than the centroid's x.
    // -------------------------------------------------------------------
    {
        OwnshipStore store;
        store.setOwnship(-26.1392, 28.2460, 90.0, 10.0, true);
        OwnshipRenderer r;
        r.attach(&store);
        r.ensureGlBuffers();
        Camera cam;
        cam.lat  = -26.1392;
        cam.lon  = 28.2460;
        cam.zoom = 11.0;
        cam.width  = kVpW;
        cam.height = kVpH;
        const bool ok = r.drawFrame(cam, store.snapshot(), kVpW, kVpH, false);
        CHECK(ok == true, "drawFrame returns true for headingDeg=90 case");

        const float* buf = r.vertexBuf();
        // Build order (see OwnshipRenderer.cpp):
        //   { n, eIn, e, e, sIn, sPt, sPt, wIn, w, w, nIn, n }
        //    0   1   2  3   4    5    6    7   8  9  10  11
        // After headingDeg=90 (90° CW):
        //   n   = (0,-rOut) → ( rOut,  0)   east of centre
        //   e   = (rOut, 0) → ( 0,    rOut) south of centre
        //   sPt = (0, rOut) → (-rOut,  0)   west of centre
        //   w   = (-rOut,0) → ( 0,   -rOut) north of centre
        const auto n   = vertAt(buf, 0);   // east after rotation
        const auto e   = vertAt(buf, 2);   // south after rotation
        const auto sPt = vertAt(buf, 6);   // west after rotation
        // Centroid
        double cx = 0.0, cy = 0.0;
        for (int i = 0; i < 12; ++i) {
            cx += buf[2 * i + 0];
            cy += buf[2 * i + 1];
        }
        cx /= 12.0; cy /= 12.0;
        CHECK(static_cast<double>(n.first) > cx + 10.0,
              "headingDeg=90 rotates 'north' outer point east of centre");
        CHECK(static_cast<double>(sPt.first) < cx - 10.0,
              "headingDeg=90 rotates 'south' outer point west of centre");
        CHECK(std::fabs(static_cast<double>(e.first) - cx) < 5.0,
              "headingDeg=90 keeps 'east' outer point at x ~ centre");
    }

    // -------------------------------------------------------------------
    // Case 3 — invalid ownship: drawFrame returns false, no buffer
    // mutation. Use a baseline buffer (all zeros from default init)
    // and verify it stays untouched.
    // -------------------------------------------------------------------
    {
        OwnshipStore store;
        store.setOwnship(0.0, 0.0, 0.0, 0.0, /*valid=*/false);
        OwnshipRenderer r;
        r.attach(&store);
        r.ensureGlBuffers();
        Camera cam;
        cam.lat  = -26.1392;
        cam.lon  = 28.2460;
        cam.zoom = 11.0;
        cam.width  = kVpW;
        cam.height = kVpH;
        const bool ok = r.drawFrame(cam, store.snapshot(), kVpW, kVpH, false);
        CHECK(ok == false, "drawFrame returns false for invalid ownship");
        const float* buf = r.vertexBuf();
        bool allZero = true;
        for (std::size_t i = 0; i < OwnshipRenderer::kVertexBufFloats; ++i) {
            if (buf[i] != 0.0f) { allZero = false; break; }
        }
        CHECK(allZero, "vertexBuf untouched when ownship invalid");
    }

    // -------------------------------------------------------------------
    // Case 4 — no store attached: drawFrame returns false, no buffer
    // mutation.
    // -------------------------------------------------------------------
    {
        OwnshipRenderer r;
        r.ensureGlBuffers();
        Camera cam;
        cam.width  = kVpW;
        cam.height = kVpH;
        OwnshipState own{-26.0, 28.0, 90.0, 10.0, /*valid=*/true};
        const bool ok = r.drawFrame(cam, own, kVpW, kVpH, false);
        CHECK(ok == false, "drawFrame returns false with no store attached");
        const float* buf = r.vertexBuf();
        bool allZero = true;
        for (std::size_t i = 0; i < OwnshipRenderer::kVertexBufFloats; ++i) {
            if (buf[i] != 0.0f) { allZero = false; break; }
        }
        CHECK(allZero, "vertexBuf untouched when no store attached");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_renderer_draw_chevron_test: all checks passed\n");
    return 0;
}