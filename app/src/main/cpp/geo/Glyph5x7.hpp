// Glyph5x7.hpp — hand-coded 5x7 ASCII font rasterizer (Step 10
//                follow-up — obstacle label glyph atlas).
//
// Public-domain 5x7 ASCII font. 40 glyphs total: 0-9, A-Z, and
// the four separators `_-. `. The atlas cell at index 0 contains
// '0' (which also serves as the fallback for any unmapped input
// character — the `glyphIndex()` default branch returns 0).
//
// Encoding per glyph: `uint8_t rows[7]`. Each byte is one ROW of
// the glyph, with the 5 LSBs being the column pixels. MSB is
// always 0. A "1" bit is an on-pixel (white in the atlas).
//
// IMPORTANT — bit convention: bit 0 of each row byte is the
// RIGHTMOST pixel of the 5-wide body. This matches the standard
// Adafruit GFX / TomThumb 5x7 font format. The procedural
// rasterizers below (rasterizeAll / rasterizeAllOutlined) treat
// this as "bit 0 = leftmost" for display — that mismatch is
// historic and is left in place because the procedural path is
// gated off by kZoomDrawLabels = 99.0 in ObstacleRenderer.cpp
// (see glyph-5x7-bit-convention memory). The Phase 2 follow-up
// SDF label path does NOT use these rasterizers — it bakes the
// atlas in the correct orientation in app/scripts/sdf_atlas_gen.py
// and reads the corrected bitmap via SdfAtlas5x7.
//
// Example: 'A' = { 0x02, 0x05, 0x05, 0x07, 0x05, 0x05, 0x05 }
//
//   . . # . .   <- 0x02 = 00010  (bit 1, the apex)
//   . # . # .   <- 0x05 = 00101
//   . # . # .   <- 0x05
//   . # # # .   <- 0x07 = 00111  (the crossbar)
//   . # . # .   <- 0x05
//   . # . # .   <- 0x05
//   . # . # .   <- 0x05
//
// Layout in the 16x16 atlas cell: 5 cols L margin, 6 R margin,
// 4 rows T margin, 5 B margin. The 5-wide glyph sits at columns
// 5..9 and the 7-tall glyph sits at rows 4..10 of each cell.
// That centers the glyph horizontally and gives a slight
// bottom-bias (text reads as "balanced" on a dot above a marker).
//
// On-pixel color: white (255, 255, 255, 255). Off-pixels:
// transparent (0, 0, 0, 0). The existing label fragment shader
// does straight alpha blend against the obstacle colour, so
// white-on-transparent maps to white-on-dot.
//
// Failure modes: none at runtime. The font data is `constexpr`
// and the rasterizer is a tight loop. A typo in a row byte
// produces a wrong glyph at that index — caught by the per-glyph
// coverage test in obstacle_label_atlas_test.cpp.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "geo/ObstacleLabelAtlas.hpp"

namespace aviation::geo {

// Number of glyphs in the atlas (mirrors ObstacleLabelAtlas::kNumGlyphs).
inline constexpr std::size_t kGlyph5x7Count = ObstacleLabelAtlas::kNumGlyphs;

// 5x7 font table. Index order matches `ObstacleLabelAtlas::glyphIndex`:
//   0..9    -> '0'..'9'   (note: '0' at index 0 is ALSO the
//                          fallback for unknown / non-printable
//                          input — see ObstacleLabelAtlas::glyphIndex
//                          default branch which returns 0)
//   10..35  -> 'A'..'Z'
//   36..39  -> '_' '-' '.' ' '
//
// Each entry is 7 bytes, one byte per row, 5 LSBs are the
// column pixels (left to right). MSB is always 0.
inline constexpr std::array<std::array<std::uint8_t, 7>, kGlyph5x7Count>
kGlyph5x7Data = {{
    // 0: '0' (also the fallback for unknown chars)
    { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E },
    // 1: '1'
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },
    // 2: '2'
    { 0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F },
    // 3: '3'
    { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E },
    // 4: '4'
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 },
    // 5: '5'
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },
    // 6: '6'
    { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E },
    // 7: '7'
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },
    // 8: '8'
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },
    // 9: '9'
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C },

    // 10: 'A'
    { 0x04, 0x0A, 0x11, 0x11, 0x1F, 0x11, 0x11 },
    // 11: 'B'
    { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E },
    // 12: 'C'
    { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E },
    // 13: 'D'
    { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E },
    // 14: 'E'
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F },
    // 15: 'F'
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 },
    // 16: 'G'
    { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E },
    // 17: 'H'
    { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 },
    // 18: 'I'
    { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E },
    // 19: 'J'
    { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C },
    // 20: 'K'
    { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 },
    // 21: 'L'
    { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F },
    // 22: 'M'
    { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 },
    // 23: 'N'
    { 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 },
    // 24: 'O'
    { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },
    // 25: 'P'
    { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 },
    // 26: 'Q'
    { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D },
    // 27: 'R'
    { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 },
    // 28: 'S'
    { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E },
    // 29: 'T'
    { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 },
    // 30: 'U'
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },
    // 31: 'V'
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 },
    // 32: 'W'
    { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A },
    // 33: 'X'
    { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 },
    // 34: 'Y'
    { 0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04 },
    // 35: 'Z'
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F },

    // 36: '_'
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F },
    // 37: '-'
    { 0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00 },
    // 38: '.'
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04 },
    // 39: ' '
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    // 40: '('
    { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 },
    // 41: ')'
    { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 },
}};

// Rasterize all 40 glyphs into a 256x256 RGBA buffer (one
// glyph per 16x16 cell, top-left to bottom-right). Each on-pixel
// is white-opaque; off-pixels are transparent. Index 0 contains
// '0', which also serves as the fallback glyph for unknown chars.
//
// `out` must point to at least
//   ObstacleLabelAtlas::kAtlasSizePx *
//   ObstacleLabelAtlas::kAtlasSizePx * 4
// bytes of storage. Buffer is fully written — no read-modify-write
// of any prior contents.
inline void rasterizeAll(std::uint8_t* out) noexcept {
    constexpr std::size_t kCell = ObstacleLabelAtlas::kGlyphSizePx;
    constexpr std::size_t kAtlas = ObstacleLabelAtlas::kAtlasSizePx;

    // Start fully transparent.
    for (std::size_t i = 0; i < kAtlas * kAtlas * 4; ++i) {
        out[i] = 0;
    }

    // Cell offsets: glyph 0 at top-left, glyph 39 at bottom-right.
    // 16 cells per row, 16x16 = 256 px atlas.
    for (std::size_t gi = 0; gi < kGlyph5x7Count; ++gi) {
        const std::size_t cellX = (gi % 16) * kCell;
        const std::size_t cellY = (gi / 16) * kCell;
        // Layout within the 16x16 cell. The 5-wide glyph sits at
        // columns 5..9 (5 L-margin, 6 R-margin). The 7-tall glyph
        // sits at rows 4..10 (4 T-margin, 5 B-margin).
        constexpr std::size_t kXOffset = 5;
        constexpr std::size_t kYOffset = 4;
        for (std::size_t row = 0; row < 7; ++row) {
            const std::uint8_t bits = kGlyph5x7Data[gi][row];
            for (std::size_t col = 0; col < 5; ++col) {
                // Bit 0 = leftmost pixel. Shift right then mask.
                if ((bits >> col) & 0x01u) {
                    const std::size_t px = cellX + kXOffset + col;
                    const std::size_t py = cellY + kYOffset + row;
                    const std::size_t idx = (py * kAtlas + px) * 4;
                    out[idx + 0] = 255; // R
                    out[idx + 1] = 255; // G
                    out[idx + 2] = 255; // B
                    out[idx + 3] = 255; // A
                }
            }
        }
    }
}

// Rgba8 — minimal 4-channel colour for the outlined-rasterizer input.
// Mirror of geo/AirspaceRenderer's Rgba8; gated so this header is
// self-contained without colliding when AirspaceRenderer.hpp is
// also in the include chain (it always is, transitively, via
// AerodromeStore.hpp / ObstacleStore.hpp / Engine.hpp).
#ifndef AVIATION_RGBA8_DEFINED
#define AVIATION_RGBA8_DEFINED
struct Rgba8 {
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
    std::uint8_t a;
};
#endif

// Rasterize all 40 glyphs with a 1-px outline (any 8-neighbour of an
// on-pixel is the outline colour). The on-pixel stays the foreground
// colour. Used by Phase 2 (aerodrome labels) to draw white text with
// a thick black ring so the ICAO reads on top of any tile / airspace
// polygon colour.
//
// Algorithm:
//   (1) For each on-pixel, paint the 3x3 neighbourhood centred on
//       that pixel with the outline colour. (Dilation by 1 px in the
//       L-infinity metric — a "Manhattan + diagonal" ring.)
//   (2) Paint the on-pixel itself with the foreground colour on top
//       of any outline that overlapped it.
//
// The two-pass approach is mandatory: if we painted fg first then
// dilated, the outline would overwrite the interior. The fg-on-top
// step keeps the original glyph silhouette intact.
//
// The cell's 5/6/4/5 margin gives 5 px of clearance around the 5x7
// glyph, which easily fits a 1-px dilation on all sides. The raster
// is clipped to the cell so a 1-px ring stays inside the 16x16 box.
inline void rasterizeAllOutlined(std::uint8_t* out,
                                 Rgba8 fg,
                                 Rgba8 outline) noexcept {
    constexpr std::size_t kCell = ObstacleLabelAtlas::kGlyphSizePx;
    constexpr std::size_t kAtlas = ObstacleLabelAtlas::kAtlasSizePx;

    // Start fully transparent.
    for (std::size_t i = 0; i < kAtlas * kAtlas * 4; ++i) {
        out[i] = 0;
    }

    for (std::size_t gi = 0; gi < kGlyph5x7Count; ++gi) {
        const std::size_t cellX = (gi % 16) * kCell;
        const std::size_t cellY = (gi / 16) * kCell;
        constexpr std::size_t kXOffset = 5;
        constexpr std::size_t kYOffset = 4;

        // Pass 1: paint the outline (3x3 dilate, clipped to cell).
        for (std::size_t row = 0; row < 7; ++row) {
            const std::uint8_t bits = kGlyph5x7Data[gi][row];
            for (std::size_t col = 0; col < 5; ++col) {
                if ((bits >> col) & 0x01u) {
                    const std::size_t cx = cellX + kXOffset + col;
                    const std::size_t cy = cellY + kYOffset + row;
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            // dx,dy in {-1,0,1}; use signed arithmetic.
                            const long nx_l = static_cast<long>(cx)
                                            + static_cast<long>(dx);
                            const long ny_l = static_cast<long>(cy)
                                            + static_cast<long>(dy);
                            if (nx_l < static_cast<long>(cellX)
                             || nx_l >= static_cast<long>(cellX + kCell)
                             || ny_l < static_cast<long>(cellY)
                             || ny_l >= static_cast<long>(cellY + kCell)) {
                                continue;
                            }
                            const std::size_t idx = (static_cast<std::size_t>(ny_l)
                                                    * kAtlas
                                                    + static_cast<std::size_t>(nx_l))
                                                   * 4;
                            out[idx + 0] = outline.r;
                            out[idx + 1] = outline.g;
                            out[idx + 2] = outline.b;
                            out[idx + 3] = outline.a;
                        }
                    }
                }
            }
        }

        // Pass 2: paint the on-pixels with fg on top of the outline.
        for (std::size_t row = 0; row < 7; ++row) {
            const std::uint8_t bits = kGlyph5x7Data[gi][row];
            for (std::size_t col = 0; col < 5; ++col) {
                if ((bits >> col) & 0x01u) {
                    const std::size_t px = cellX + kXOffset + col;
                    const std::size_t py = cellY + kYOffset + row;
                    const std::size_t idx = (py * kAtlas + px) * 4;
                    out[idx + 0] = fg.r;
                    out[idx + 1] = fg.g;
                    out[idx + 2] = fg.b;
                    out[idx + 3] = fg.a;
                }
            }
        }
    }
}

// Pack helper deleted in Phase 2 follow-up: the SDF atlas is baked
// once at build time in app/scripts/sdf_atlas_gen.py in the correct
// orientation, so the C++ side never has to know about the data
// convention. AerodromeRenderer reads the SDF bytes via SdfAtlas5x7
// and the shader samples them directly; the bit-reversal step that
// used to live here is no longer needed.

} // namespace aviation::geo
