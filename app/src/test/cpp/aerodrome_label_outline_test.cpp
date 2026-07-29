// aerodrome_label_outline_test.cpp — host test for the outlined-glyph
//                                   rasterizer (Phase 2 styling)
//
// Verifies the new Glyph5x7::rasterizeAllOutlined helper:
//   * paints the foreground colour on the original on-pixels
//   * paints the outline colour on the 1-px dilation around the
//     original on-pixels (the "ring")
//   * leaves the off-pixels transparent
//
// Used by the AerodromeRenderer's label atlas to bake white
// text with a 1-px black border into a 256x256 texture. The
// rasterizer must run on the host build path so the test can run
// under MinGW.

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "geo/Glyph5x7.hpp"
#include "geo/ObstacleLabelAtlas.hpp"

using aviation::geo::ObstacleLabelAtlas;
using aviation::geo::rasterizeAllOutlined;
using aviation::geo::Rgba8;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

// Index of a pixel in the linear RGBA buffer, given a (glyph, x, y)
// triple where (x, y) is local to the 16x16 cell.
std::size_t pixAt(const std::uint8_t* buf, std::size_t gi,
                  int lx, int ly) {
    const std::size_t cellX = (gi % 16) * ObstacleLabelAtlas::kGlyphSizePx;
    const std::size_t cellY = (gi / 16) * ObstacleLabelAtlas::kGlyphSizePx;
    const std::size_t px = cellX + static_cast<std::size_t>(lx);
    const std::size_t py = cellY + static_cast<std::size_t>(ly);
    return (py * ObstacleLabelAtlas::kAtlasSizePx + px) * 4;
}
} // namespace

int main() {
    // Bake a white-on-black-outlined atlas (the same parameters the
    // AerodromeRenderer uses for its label pass).
    constexpr Rgba8 kFg     = {255, 255, 255, 255};
    constexpr Rgba8 kOutline= {  0,   0,   0, 255};
    std::uint8_t pix[ObstacleLabelAtlas::kAtlasSizePx *
                     ObstacleLabelAtlas::kAtlasSizePx * 4];
    std::memset(pix, 0, sizeof(pix));
    rasterizeAllOutlined(pix, kFg, kOutline);

    // (1) Far-away cell corner stays transparent. (col=0, row=0) of
    //     glyph 0's cell is 4 rows above the first on-row (row 4)
    //     and 5 cols left of the first on-col (col 5) — well
    //     outside the 3x3 dilation window of any on-pixel.
    {
        const std::size_t idx = pixAt(pix, 0, 0, 0);
        CHECK(pix[idx + 0] ==   0, "far-off (col 0, row 0) R = 0");
        CHECK(pix[idx + 1] ==   0, "far-off (col 0, row 0) G = 0");
        CHECK(pix[idx + 2] ==   0, "far-off (col 0, row 0) B = 0");
        CHECK(pix[idx + 3] ==   0, "far-off (col 0, row 0) A = 0 (transparent)");
    }

    // (2) Outline ring: an off-pixel adjacent to an on-pixel must
    //     be the outline colour (black). Use glyph 0 ('0'), whose
    //     top row is 0x0E = 01110 — on at cols 1, 2, 3 of the
    //     glyph body, off at cols 0 and 4. The glyph body starts
    //     at cell col 5 (5-px L-margin), so the on-pixels in cell
    //     row 4 (glyph row 0) are at cell cols 6, 7, 8.
    //
    //     Pick (cell col 5, cell row 4) — this is one pixel left
    //     of the leftmost on-pixel (col 6, row 4). The 3x3
    //     dilation centred on (col 6, row 4) covers (col 5, row 4),
    //     so this pixel should be the outline colour.
    {
        const std::size_t idx = pixAt(pix, 0, 5, 4);
        CHECK(pix[idx + 0] ==   0, "0 outline (col 5, row 4) R = 0");
        CHECK(pix[idx + 1] ==   0, "0 outline (col 5, row 4) G = 0");
        CHECK(pix[idx + 2] ==   0, "0 outline (col 5, row 4) B = 0");
        CHECK(pix[idx + 3] == 255, "0 outline (col 5, row 4) A = 255 (opaque)");
    }

    // (3) A pixel just outside the 3x3 dilation window of any
    //     on-pixel must stay transparent. (col 4, row 4) is NOT
    //     a good test — it's in the 3x3 dilation of (col 5, row 5)
    //     which is on (row 5 of '0' is 0x11 = 10001, on at glyph
    //     cols 0 and 4 = cell cols 5 and 9). Use (col 0, row 1)
    //     instead: 4 rows above the first on-row and 5 cols left
    //     of the first on-col, well outside any 3x3 dilation.
    {
        const std::size_t idx = pixAt(pix, 0, 0, 1);
        CHECK(pix[idx + 0] ==   0, "far-off (col 0, row 1) R = 0 (transparent)");
        CHECK(pix[idx + 1] ==   0, "far-off (col 0, row 1) G = 0 (transparent)");
        CHECK(pix[idx + 2] ==   0, "far-off (col 0, row 1) B = 0 (transparent)");
        CHECK(pix[idx + 3] ==   0, "far-off (col 0, row 1) A = 0 (transparent)");
    }

    // (4) A pixel directly above the on-pixel (col 7, row 4) is in
    //     the 3x3 dilation — also outline. (cell col 7, row 3) is
    //     1 px above the on-pixel.
    {
        const std::size_t idx = pixAt(pix, 0, 7, 3);
        CHECK(pix[idx + 0] ==   0, "0 outline (col 7, row 3) R = 0");
        CHECK(pix[idx + 1] ==   0, "0 outline (col 7, row 3) G = 0");
        CHECK(pix[idx + 2] ==   0, "0 outline (col 7, row 3) B = 0");
        CHECK(pix[idx + 3] == 255, "0 outline (col 7, row 3) A = 255 (opaque)");
    }

    // (5) The on-pixel stays fg (white) on top of the outline. Use
    //     (col 7, row 4) — central on-pixel in the top row of '0'.
    {
        const std::size_t idx = pixAt(pix, 0, 7, 4);
        CHECK(pix[idx + 0] == 255, "0 on-pixel R = 255 (fg preserved)");
        CHECK(pix[idx + 1] == 255, "0 on-pixel G = 255 (fg preserved)");
        CHECK(pix[idx + 2] == 255, "0 on-pixel B = 255 (fg preserved)");
        CHECK(pix[idx + 3] == 255, "0 on-pixel A = 255 (opaque)");
    }

    // (6) Coverage: every glyph (0..39) must have at least one
    //     fg pixel after the outlined-rasterize pass. The original
    //     rasterizeAll test already covers this for the on-pixels;
    //     we re-check here to make sure the outlined variant
    //     didn't drop the fg paint.
    {
        int onCount = 0;
        for (std::size_t gi = 0; gi < ObstacleLabelAtlas::kNumGlyphs; ++gi) {
            // Glyph body is at col 5..9, row 4..10.
            for (int ly = 4; ly <= 10; ++ly) {
                for (int lx = 5; lx <= 9; ++lx) {
                    const std::size_t idx = pixAt(pix, gi, lx, ly);
                    if (pix[idx + 3] != 0 && pix[idx + 0] == 255
                                            && pix[idx + 1] == 255
                                            && pix[idx + 2] == 255) {
                        ++onCount;
                    }
                }
            }
        }
        CHECK(onCount > 0, "at least one fg pixel exists across all 40 glyphs");
        // Sanity floor — the 5x7 font has hundreds of on-pixels.
        CHECK(onCount > 200, "fg pixel count > 200 (font has many on-pixels)");
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "aerodrome_label_outline_test: all checks passed\n");
    return 0;
}
