// obstacle_label_atlas_test.cpp — pure-logic test for ObstacleLabelAtlas.
//
// Exercises only the host-buildable half: constants + glyphIndex() +
// Glyph5x7::rasterizeAll() per-glyph coverage. The GL upload
// (init() + drawText) is NDK-only and tested on-device.

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "geo/Glyph5x7.hpp"
#include "geo/ObstacleLabelAtlas.hpp"

using aviation::geo::ObstacleLabelAtlas;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

void checkChar(char c, std::uint8_t expected, const char* msg) {
    const auto got = ObstacleLabelAtlas::glyphIndex(c);
    if (got != expected) {
        std::fprintf(stderr, "FAIL: %s: glyphIndex('%c' = 0x%02x) expected %u got %u\n",
                    msg, c, static_cast<unsigned char>(c),
                    static_cast<unsigned>(expected), static_cast<unsigned>(got));
        ++g_failures;
    }
}
} // namespace

int main() {
    // (1) Constants.
    CHECK(ObstacleLabelAtlas::kNumGlyphs == 40, "40 glyphs (0-9 + A-Z + 4 separators)");
    CHECK(ObstacleLabelAtlas::kGlyphSizePx == 16, "16x16 glyph cells");
    CHECK(ObstacleLabelAtlas::kAtlasSizePx == 256, "256x256 atlas texture");
    CHECK(ObstacleLabelAtlas::kMaxLabelChars == 24, "24-char max label length");

    // (2) Digits 0-9 -> glyphs 0..9.
    for (int d = 0; d <= 9; ++d) {
        checkChar(static_cast<char>('0' + d), static_cast<std::uint8_t>(d),
                  "digit -> glyph");
    }

    // (3) A-Z -> glyphs 10..35.
    for (int i = 0; i < 26; ++i) {
        checkChar(static_cast<char>('A' + i), static_cast<std::uint8_t>(10 + i),
                  "uppercase letter -> glyph");
    }

    // (4) Separators -> glyphs 36..39.
    checkChar('_', 36, "underscore");
    checkChar('-', 37, "dash");
    checkChar('.', 38, "dot");
    checkChar(' ', 39, "space");

    // (5) Case-insensitive (lowercase maps to same glyph as uppercase).
    checkChar('a', 10, "lowercase a -> glyph 10 (same as A)");
    checkChar('z', 35, "lowercase z -> glyph 35 (same as Z)");

    // (6) Unknown / empty / non-printable -> glyph 0 (placeholder dot).
    checkChar('\0',  0, "null byte -> placeholder");
    checkChar('!',   0, "exclamation -> placeholder");
    checkChar('@',   0, "at-sign -> placeholder");
    checkChar('[',   0, "bracket -> placeholder");
    checkChar('?',   0, "question mark -> placeholder");

    // (7) isReady() is false before init() (host path).
    aviation::geo::ObstacleLabelAtlas atlas;
    CHECK(!atlas.isReady(), "atlas not ready before init()");

    // (8) init() is a no-op on host (returns false; isReady() stays false).
    CHECK(!atlas.init(), "init() is no-op on host");
    CHECK(!atlas.isReady(), "atlas still not ready after host no-op init()");

    // (9) Per-glyph coverage (Step 10 follow-up). Rasterize the
    //     hand-coded 5x7 font and inspect each of the 40 cells:
    //     * index 0 is '0' (also the fallback for unknown chars)
    //     * indices 1..9 are '1'..'9'
    //     * indices 10..35 are 'A'..'Z'
    //     * indices 36..39 are '_' '-' '.' ' '
    //     Every non-space cell must have at least one on-pixel.
    //     Index 39 (' ') is intentionally blank.
    //
    //   Cell layout: 16x16 per glyph. 5x7 glyph at (col 5..9, row 4..10).
    //   On-pixels are RGBA = (255, 255, 255, 255).
    {
        std::uint8_t pix[ObstacleLabelAtlas::kAtlasSizePx *
                         ObstacleLabelAtlas::kAtlasSizePx * 4];
        aviation::geo::rasterizeAll(pix);

        constexpr std::size_t kCell = ObstacleLabelAtlas::kGlyphSizePx;
        constexpr std::size_t kAtlas = ObstacleLabelAtlas::kAtlasSizePx;
        constexpr std::size_t kGX = 5;  // glyph x offset within cell
        constexpr std::size_t kGY = 4;  // glyph y offset within cell

        auto onPixels = [&](std::size_t gi) -> int {
            const std::size_t cellX = (gi % 16) * kCell;
            const std::size_t cellY = (gi / 16) * kCell;
            int count = 0;
            for (std::size_t row = 0; row < 7; ++row) {
                for (std::size_t col = 0; col < 5; ++col) {
                    const std::size_t px = cellX + kGX + col;
                    const std::size_t py = cellY + kGY + row;
                    const std::size_t idx = (py * kAtlas + px) * 4;
                    if (pix[idx + 3] != 0) ++count;
                }
            }
            return count;
        };

        // ' ' (index 39) is intentionally blank — it's a space
        // character, not the placeholder. Every other cell MUST
        // have at least one on-pixel; otherwise a glyph is
        // missing/blank and labels will read as gaps.
        for (std::size_t gi = 0; gi < ObstacleLabelAtlas::kNumGlyphs; ++gi) {
            const int got = onPixels(gi);
            if (gi == 39) {
                // Space — on-pixel count must be exactly 0.
                if (got != 0) {
                    std::fprintf(stderr, "FAIL: space (glyph 39) should be blank, "
                                "got %d on-pixels\n", got);
                    ++g_failures;
                }
                continue;
            }
            if (got < 1) {
                std::fprintf(stderr, "FAIL: glyph %zu has ZERO on-pixels "
                            "(blank?)\n", gi);
                ++g_failures;
            }
        }
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "obstacle_label_atlas_test: all checks passed\n");
    return 0;
}