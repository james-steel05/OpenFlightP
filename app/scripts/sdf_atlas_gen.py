#!/usr/bin/env python3
# sdf_atlas_gen.py — bake a 256x256 RGBA8 SDF atlas for the 5x7 ASCII
#                     font used by AerodromeRenderer (Phase 2 follow-up).
#
# One-off offline data prep, NOT a Gradle build hook. The output is
# committed to app/src/main/assets/sdf_atlas.bin and shipped in the APK.
# The C++ side (geo/SdfAtlas5x7.cpp) reads it on the JNI worker thread,
# uploads to GL on the GL thread, and the AerodromeRenderer's label
# shader samples it to antialias the glyph edge.
#
# Pure stdlib — no numpy/scipy. The 2-pass 8-neighbour Chamfer distance
# transform is plenty for a 5x7 font at 16-px cells; a 4-px diameter
# interior is enough to give a clean SDF.
#
# Format spec (also pinned in app/src/test/cpp/sdf_atlas_loader_test.cpp):
#   256x256 RGBA8, exactly 262144 bytes.
#     R = 255 if the pixel is inside a glyph body, 0 otherwise
#     G = 0
#     B = 0
#     A = clamped unsigned distance magnitude, 0 at the glyph edge,
#         255 at the cell-pixel farthest from any edge in the 16x16
#         cell that pixel lives in. The alpha is scaled to fit the
#         largest distance observed anywhere in the atlas, so the
#         entire 0..255 range is used (no quantization headroom).
#
# Usage:
#   python app/scripts/sdf_atlas_gen.py [--out app/src/main/assets/sdf_atlas.bin]
#
# This is a sibling of ofmx_to_csv.py: also offline, also committed
# output, also a hand-rolled stdlib script. If you change
# kGlyph5x7Data in app/src/main/cpp/geo/Glyph5x7.hpp, you MUST
# mirror the change here. The tables below are intentionally
# duplicated; the alternative is parsing C++ from Python which is
# the kind of cleverness that breaks silently.

import argparse
import os
import sys

# ---------------------------------------------------------------------------
# 5x7 font data. KEEP IN SYNC WITH kGlyph5x7Data in
# app/src/main/cpp/geo/Glyph5x7.hpp.
#
# Encoding: each byte is one ROW of the 5-wide glyph. The 5 LSBs are
# the column pixels. bit 0 = RIGHTMOST (standard Adafruit GFX /
# TomThumb 5x7 convention). See sdf_atlas_5x7_test for the lock-in
# test that catches the orientation bug at the host level.
# ---------------------------------------------------------------------------
K_GLYPH5X7_DATA = (
    # 0: '0' (also the fallback for unknown chars)
    (0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E),
    # 1: '1'
    (0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E),
    # 2: '2'
    (0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F),
    # 3: '3'
    (0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E),
    # 4: '4'
    (0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02),
    # 5: '5'
    (0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E),
    # 6: '6'
    (0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E),
    # 7: '7'
    (0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08),
    # 8: '8'
    (0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E),
    # 9: '9'
    (0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C),

    # 10: 'A'
    (0x04, 0x0A, 0x11, 0x11, 0x1F, 0x11, 0x11),
    # 11: 'B'
    (0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E),
    # 12: 'C'
    (0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E),
    # 13: 'D'
    (0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E),
    # 14: 'E'
    (0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F),
    # 15: 'F'
    (0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10),
    # 16: 'G'
    (0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E),
    # 17: 'H'
    (0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11),
    # 18: 'I'
    (0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E),
    # 19: 'J'
    (0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C),
    # 20: 'K'
    (0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11),
    # 21: 'L'
    (0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F),
    # 22: 'M'
    (0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11),
    # 23: 'N'
    (0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11),
    # 24: 'O'
    (0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),
    # 25: 'P'
    (0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10),
    # 26: 'Q'
    (0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D),
    # 27: 'R'
    (0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11),
    # 28: 'S'
    (0x0E, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E),
    # 29: 'T'
    (0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04),
    # 30: 'U'
    (0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),
    # 31: 'V'
    (0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04),
    # 32: 'W'
    (0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A),
    # 33: 'X'
    (0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11),
    # 34: 'Y'
    (0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04),
    # 35: 'Z'
    (0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F),

    # 36: '_'
    (0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F),
    # 37: '-'
    (0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00),
    # 38: '.'
    (0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06),
    # 39: ' '
    (0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00),
    # 40: '('
    (0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02),
    # 41: ')'
    (0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08),
)

# 16x16 cell, 5x7 body at (5..9, 4..10) — matches rasterizeAll in
# geo/Glyph5x7.hpp. Body offset is 5 cols L, 4 rows T.
K_CELL_PX = 16
K_BODY_COLS = 5
K_BODY_ROWS = 7
K_X_OFFSET = 5
K_Y_OFFSET = 4

# Cap on the chamfer distance. The cell is 16 px wide, so the max
# useful distance is bounded by the cell size. Capping at 8 means
# any pixel more than 8 chamfer-units (~2.4 cells cardinal) from
# the edge is treated as "fully outside" by the shader.
K_DIST_CAP = 8

# 16 cells per row in the 256-px atlas.
K_CELLS_PER_ROW = K_CELL_PX  # = 16 (16 cols x 16 rows of cells)
K_NUM_GLYPHS = 42

# Atlas size in bytes: 256*256*4.
K_ATLAS_BYTES = K_CELL_PX * K_CELL_PX * K_CELLS_PER_ROW * K_CELLS_PER_ROW * 4


def rasterize_glyph(glyph_index):
    """Return a 16x16 binary grid (0/1) for the given glyph.

    Bit 0 of the source byte is the RIGHTMOST cell column of the
    5-wide body. We set cell pixel at body col (4 - c) when bit c
    of the source byte is set, so a glyph like 'D' (data 0x1E) ends
    up with R=255 at cell cols 0..3 of row 0 (the flat top going
    right), which is what an actual 'D' looks like.
    """
    grid = [[0] * K_CELL_PX for _ in range(K_CELL_PX)]
    rows = K_GLYPH5X7_DATA[glyph_index]
    for r in range(K_BODY_ROWS):
        byte = rows[r] & 0x1F
        for c in range(K_BODY_COLS):
            if (byte >> c) & 1:
                # bit c set -> body col (4 - c) is lit
                body_col = K_BODY_COLS - 1 - c
                grid[K_Y_OFFSET + r][K_X_OFFSET + body_col] = 1
    return grid


def chamfer_distance(grid):
    """Return a 16x16 grid of chamfer distances (integer units) where
    0 means 'at the nearest 4-connected edge of the same kind'.

    The grid is 0/1. We compute two passes:
      * d_outside[y][x] = chamfer distance to the nearest 1-cell
        (for 0-cells, starting from INFINITY; for 1-cells, starting
        from 0).
      * d_inside[y][x]  = same, but for 0-cells (the interior
        distance from inside pixels to the outside).

    Weights: cardinal neighbours = 3, diagonal = 4 (standard
    8-neighbour Chamfer with these weights, which is the
    Danielsson 1980 / Borgefors 1986 approximation of true
    Euclidean distance with ~4% relative error — fine for a 5x7
    font where we only care about pixel-precise antialiasing).

    Both passes use the same forward-then-backward two-sweep.
    """
    INF = 1 << 20
    n = K_CELL_PX

    def two_pass(src):
        # `src` is the binary grid to compute distances to (1-cells of
        # src are the sources, distance 0). For "distance to nearest
        # inside" pass src = grid; for "distance to nearest outside"
        # pass src = inverted grid. Without passing src explicitly,
        # the inner function would close over the outer `grid` for
        # both passes and produce identical outputs — which is the
        # bug that made alpha=0 for the top of the '0' glyph on the
        # first run.
        d = [[INF] * n for _ in range(n)]
        for y in range(n):
            for x in range(n):
                if src[y][x] == 1:
                    d[y][x] = 0
        # Forward pass.
        for y in range(n):
            for x in range(n):
                if y > 0 and x > 0:
                    v = d[y-1][x-1] + 4
                    if v < d[y][x]:
                        d[y][x] = v
                if y > 0:
                    v = d[y-1][x] + 3
                    if v < d[y][x]:
                        d[y][x] = v
                if y > 0 and x < n-1:
                    v = d[y-1][x+1] + 4
                    if v < d[y][x]:
                        d[y][x] = v
                if x > 0:
                    v = d[y][x-1] + 3
                    if v < d[y][x]:
                        d[y][x] = v
        # Backward pass.
        for y in range(n-1, -1, -1):
            for x in range(n-1, -1, -1):
                if y < n-1 and x < n-1:
                    v = d[y+1][x+1] + 4
                    if v < d[y][x]:
                        d[y][x] = v
                if y < n-1:
                    v = d[y+1][x] + 3
                    if v < d[y][x]:
                        d[y][x] = v
                if y < n-1 and x > 0:
                    v = d[y+1][x-1] + 4
                    if v < d[y][x]:
                        d[y][x] = v
                if x < n-1:
                    v = d[y][x+1] + 3
                    if v < d[y][x]:
                        d[y][x] = v
        return d

    # Distance from each pixel to the nearest 1-cell of `grid`.
    d_to_inside = two_pass(grid)
    # Distance from each pixel to the nearest 0-cell of `grid`,
    # computed by inverting the grid (so 0-cells of `grid` become
    # 1-cells of `inv`) and re-running. For pixels that were
    # originally 1, d_to_outside is the distance to the nearest
    # edge of the glyph body.
    inv = [[1 - v for v in row] for row in grid]
    d_to_outside = two_pass(inv)
    return d_to_inside, d_to_outside


def build_cell(glyph_index):
    """Return (inside_mask, distance_magnitude) for a 16x16 cell.

    inside_mask[y][x] = True if the pixel is inside the glyph body.
    distance_magnitude[y][x] = integer chamfer distance to the
        nearest edge (zero at the edge, positive going either inward
        or outward), capped at K_DIST_CAP chamfer units.

    The cap is necessary because a glyph like ' ' (all-off) or
    '_'/'.' (mostly-off) has outside pixels that are arbitrarily
    far from any inside pixel. The 2-pass Chamfer would leave
    them at INF. Capping at K_DIST_CAP means they're treated as
    "effectively outside" — the shader paints them as fully
    transparent.
    """
    grid = rasterize_glyph(glyph_index)
    d_to_inside, d_to_outside = chamfer_distance(grid)
    inside_mask = [[bool(grid[y][x]) for x in range(K_CELL_PX)]
                   for y in range(K_CELL_PX)]
    dist_mag = [[0] * K_CELL_PX for _ in range(K_CELL_PX)]
    for y in range(K_CELL_PX):
        for x in range(K_CELL_PX):
            if inside_mask[y][x]:
                d = d_to_outside[y][x]
            else:
                d = d_to_inside[y][x]
            if d < 0:
                d = 0
            elif d > K_DIST_CAP:
                d = K_DIST_CAP
            dist_mag[y][x] = d
    return inside_mask, dist_mag


def quantize_atlas(cells):
    """cells is a list of (inside_mask, dist_mag) per glyph.

    Returns the 256x256 RGBA8 byte array and the max distance found
    (so the caller can sanity-check the dynamic range).
    """
    # Find the maximum distance across the whole atlas.
    max_d = 0
    for _, dist_mag in cells:
        for row in dist_mag:
            for v in row:
                if v > max_d:
                    max_d = v
    if max_d < 1:
        max_d = 1  # avoid divide-by-zero (and silent failure)
    # RGBA8 byte array.
    atlas = bytearray(K_ATLAS_BYTES)
    for gi, (inside_mask, dist_mag) in enumerate(cells):
        cell_col = gi % K_CELLS_PER_ROW
        cell_row = gi // K_CELLS_PER_ROW
        cell_origin_x = cell_col * K_CELL_PX
        cell_origin_y = cell_row * K_CELL_PX
        for y in range(K_CELL_PX):
            for x in range(K_CELL_PX):
                atlas_x = cell_origin_x + x
                atlas_y = cell_origin_y + y
                idx = (atlas_y * 256 + atlas_x) * 4
                if inside_mask[y][x]:
                    atlas[idx + 0] = 255  # R: inside
                else:
                    atlas[idx + 0] = 0    # R: outside
                atlas[idx + 1] = 0
                atlas[idx + 2] = 0
                # Scale magnitude to 0..255, clamped.
                mag = dist_mag[y][x]
                if mag <= 0:
                    a = 0
                else:
                    a = (mag * 255 + max_d // 2) // max_d
                    if a > 255:
                        a = 255
                atlas[idx + 3] = a
    return atlas, max_d


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    default_out = os.path.join(
        os.path.dirname(os.path.abspath(__file__)),
        "..", "src", "main", "assets", "sdf_atlas.bin",
    )
    parser.add_argument("--out", default=default_out,
                        help=f"output path (default: {default_out})")
    args = parser.parse_args()

    cells = [build_cell(gi) for gi in range(K_NUM_GLYPHS)]
    atlas, max_d = quantize_atlas(cells)

    out_dir = os.path.dirname(args.out)
    if out_dir and not os.path.isdir(out_dir):
        os.makedirs(out_dir, exist_ok=True)
    with open(args.out, "wb") as f:
        f.write(atlas)

    # Sanity print — the host test will assert these more rigorously.
    print(f"wrote {len(atlas)} bytes to {args.out}")
    print(f"max chamfer distance across all glyphs: {max_d}")
    inside_count = sum(1 for y in range(K_CELL_PX) for x in range(K_CELL_PX)
                       if cells[0][0][y][x])
    print(f"glyph '0' inside-pixel count: {inside_count} (expected ~14-22)")


if __name__ == "__main__":
    main()
