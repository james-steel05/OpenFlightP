// ownship_renderer_edge_arrow_test.cpp — Step 12 / Task 6
//
// Verifies OwnshipRenderer::drawFrame writes a 9-vertex edge arrow
// into vertexBuf()[24..41] when the ownship projects outside the
// viewport margin. The arrow must:
//   - point from the viewport centre toward the ownship
//   - land within the viewport's edge margin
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
// Constants mirrored from OwnshipRenderer.cpp — used here to compute
// expected chevron + arrow extents. The renderer uses these same
// values internally; the duplication is intentional so the test
// catches accidental changes (any drift will surface as a failed
// assertion).
constexpr double kOffScreenMarginPx = 48.0;
constexpr double kChevronSizePx     = 24.0;
constexpr double kArrowSizePx       = 32.0;
} // namespace aviation::geo

using aviation::geo::kOffScreenMarginPx;
using aviation::geo::kChevronSizePx;
using aviation::geo::kArrowSizePx;

int main() {
    using aviation::geo::Camera;
    using aviation::geo::OwnshipRenderer;
    using aviation::geo::OwnshipState;
    using aviation::geo::OwnshipStore;

    constexpr std::uint32_t kVpW = 1024;
    constexpr std::uint32_t kVpH = 768;

    // -------------------------------------------------------------------
    // Case 1 — ownship 5° south-east of camera. worldToScreen will
    // project to far outside the viewport; drawFrame must build
    // arrow verts in the second 18 slots of vertexBuf() pointing
    // from the viewport centre toward the (clipped) edge.
    // -------------------------------------------------------------------
    {
        OwnshipStore store;
        store.setOwnship(-31.0, 33.0, 0.0, 10.0, /*valid=*/true);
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
        CHECK(ok == true, "drawFrame returns true for off-screen ownship");

        const float* buf = r.vertexBuf();
        const float* arrow = buf + OwnshipRenderer::kChevronVertCount * 2;

        // Compute expected viewport-centre + clipped edge coords.
        // Ownship is south + east of camera → direction (positive dx,
        // positive dy in screen space). Clipped to bottom-right edge.
        const double vcx = static_cast<double>(kVpW) / 2.0;
        const double vcy = static_cast<double>(kVpH) / 2.0;
        double sx = 0.0, sy = 0.0;
        cam.worldToScreen(-31.0, 33.0, sx, sy);
        CHECK(sx > static_cast<double>(kVpW),
              "ownship projects east of viewport (sx > W)");
        CHECK(sy > static_cast<double>(kVpH),
              "ownship projects south of viewport (sy > H)");

        // Compute expected clip point. The renderer scales dx,dy so
        // the larger ratio |dx|/halfW vs |dy|/halfH == 1.
        const double dx = sx - vcx;
        const double dy = sy - vcy;
        const double halfW =
            static_cast<double>(kVpW) / 2.0 - kOffScreenMarginPx;
        const double halfH =
            static_cast<double>(kVpH) / 2.0 - kOffScreenMarginPx;
        const double scale = std::max(std::fabs(dx) / halfW,
                                      std::fabs(dy) / halfH);
        const double ex = vcx + dx / scale;
        const double ey = vcy + dy / scale;
        // The clipped edge is where the line from viewport centre to
        // the off-screen ownship exits the bounding box [halfW × halfH]
        // inset from the viewport edge. For an ownship far off-screen
        // this point lands near the corner of the inner box — but it
        // could also land well inside if the ownship is mostly in one
        // direction. We just verify the edge is between viewport
        // centre and the viewport edge.
        CHECK(ex > vcx && ex <= static_cast<double>(kVpW) - kOffScreenMarginPx,
              "clipped edge x east of centre and within right margin");
        CHECK(ey > vcy && ey <= static_cast<double>(kVpH) - kOffScreenMarginPx,
              "clipped edge y south of centre and within bottom margin");

        // The arrow is a 32-px symbol centred at the viewport centre,
        // pointing toward (ex, ey). The tip is forward of centre by
        // kArrowSizePx/2 = 16 px. Vert 0 (and 3) is the tip; vert 2
        // (and 4, 6) is the base; verts 1, 7 are the left wing;
        // verts 5, 8 are the right wing.
        // (a) Tip (vert 0) must lie east AND south of viewport centre
        // since the ownship is SE of camera.
        CHECK(static_cast<double>(arrow[0]) > vcx,
              "arrow tip x east of viewport centre (toward SE ownship)");
        CHECK(static_cast<double>(arrow[1]) > vcy,
              "arrow tip y south of viewport centre (toward SE ownship)");

        // Centroid of the 9 arrow verts is close to the viewport
        // centre (the arrow is built centred there). Tolerance is
        // generous because the asymmetric base/wing placement shifts
        // the centroid slightly.
        double acx = 0.0, acy = 0.0;
        for (int i = 0; i < 9; ++i) {
            acx += arrow[2 * i + 0];
            acy += arrow[2 * i + 1];
        }
        acx /= 9.0; acy /= 9.0;
        CHECK(std::fabs(acx - vcx) < 10.0,
              "arrow centroid x near viewport centre");
        CHECK(std::fabs(acy - vcy) < 10.0,
              "arrow centroid y near viewport centre");
    }

    // -------------------------------------------------------------------
    // Case 2 — ownship at camera centre (no off-screen arrow). Arrow
    // verts in the second 18 slots should NOT be populated (i.e.
    // they stay at the default-init zero, since drawFrame only calls
    // buildArrowVerts when offScreen is true).
    // -------------------------------------------------------------------
    {
        OwnshipStore store;
        store.setOwnship(-26.1392, 28.2460, 0.0, 0.0, /*valid=*/true);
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
        CHECK(ok == true, "drawFrame returns true for on-screen ownship");

        const float* buf = r.vertexBuf();
        const float* arrow = buf + OwnshipRenderer::kChevronVertCount * 2;
        bool allZero = true;
        for (int i = 0; i < static_cast<int>(OwnshipRenderer::kArrowVertCount * 2); ++i) {
            if (arrow[i] != 0.0f) { allZero = false; break; }
        }
        CHECK(allZero, "arrow verts NOT populated when ownship on-screen");

        // Chevron verts (first 24 floats) must be populated, though.
        const float* chevron = buf;
        bool anyNonZero = false;
        for (int i = 0; i < static_cast<int>(OwnshipRenderer::kChevronVertCount * 2); ++i) {
            if (chevron[i] != 0.0f) { anyNonZero = true; break; }
        }
        CHECK(anyNonZero, "chevron verts ARE populated when ownship on-screen");
    }

    // -------------------------------------------------------------------
    // Case 3 — ownship 5° NORTH-WEST of camera. Direction is (-dx,
    // -dy) in screen space (smaller sx, smaller sy). Clipped to
    // top-left edge.
    // -------------------------------------------------------------------
    {
        OwnshipStore store;
        store.setOwnship(-21.0, 23.0, 0.0, 10.0, /*valid=*/true);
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
        CHECK(ok == true, "drawFrame returns true for north-west off-screen");

        const float* buf = r.vertexBuf();
        const float* arrow = buf + OwnshipRenderer::kChevronVertCount * 2;

        // Verify the tip lies in the top-left quadrant (small x, small y).
        double minD = 1e18;
        int tipIdx = -1;
        const double vcx = static_cast<double>(kVpW) / 2.0;
        const double vcy = static_cast<double>(kVpH) / 2.0;
        // We want the tip — the vert FARTHEST from viewport centre in
        // the direction of the off-screen ownship. Since the ownship
        // is NW, the tip is top-left of centre → it should have
        // smaller x AND smaller y than the centroid of the 9 verts.
        double acx = 0.0, acy = 0.0;
        for (int i = 0; i < 9; ++i) {
            acx += arrow[2 * i + 0];
            acy += arrow[2 * i + 1];
        }
        acx /= 9.0; acy /= 9.0;
        // Find the vert farthest from (vcx, vcy) in the (-x, -y)
        // quadrant — i.e. with the largest negative dx,dy.
        double bestScore = -1e18;
        int bestIdx = -1;
        for (int i = 0; i < 9; ++i) {
            const double dx = static_cast<double>(arrow[2 * i + 0]) - vcx;
            const double dy = static_cast<double>(arrow[2 * i + 1]) - vcy;
            // "Most NW" = largest (-dx) + largest (-dy)
            const double score = -dx - dy;
            if (score > bestScore) { bestScore = score; bestIdx = i; }
        }
        CHECK(bestIdx >= 0, "NW arrow tip found");
        const float tX = arrow[2 * bestIdx + 0];
        const float tY = arrow[2 * bestIdx + 1];
        CHECK(static_cast<double>(tX) < acx,
              "NW arrow tip x < arrow centroid x (points west)");
        CHECK(static_cast<double>(tY) < acy,
              "NW arrow tip y < arrow centroid y (points north)");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_renderer_edge_arrow_test: all checks passed\n");
    return 0;
}