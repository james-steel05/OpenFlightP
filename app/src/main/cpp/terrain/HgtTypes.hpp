// HgtTypes.hpp — shared types for the NASADEM HGT terrain pipeline (M4 / Step 6)
//
// Satisfies: T-FR-04 ("HGT Extraction: Read native 16-bit signed big-endian
//            integer grids directly from downloaded 1-arc-second NASADEM
//            .hgt files.").
//
// All inputs are WGS84 decimal degrees with the project convention
// (north-positive latitude, East-positive longitude; matches
// `geometry::kSAFrame{-35, -22, 16, 33}` and the slippy inverse
// projection). One NASADEM tile covers a 1°×1° cell with 3601×3601
// samples spaced 1 arc-second apart (the extra row+column is the
// southern/western edge of the next tile).

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace aviation::terrain {

// NASADEM grid is 3601 samples per 1° cell (1-arc-second + 1 trailing edge).
inline constexpr std::uint32_t kHgtGridSide   = 3601;
inline constexpr std::uint32_t kHgtSampleCount = kHgtGridSide * kHgtGridSide;

// Sentinel used by SRTM/NASADEM for "no data" — ocean cells in land-only
// DEMs, voids in mountainous regions, etc. We keep the original sentinel
// in the parsed tile so callers can detect unmapped cells themselves.
inline constexpr std::int16_t  kHgtNoData     = -32768;

// Bytes per tile on disk: 2 bytes per sample.
inline constexpr std::uint64_t kHgtFileBytes  =
        static_cast<std::uint64_t>(kHgtSampleCount) * 2ULL;

// Hard upper bound on the number of HGT tiles the ElevationProvider
// keeps in memory at once (DO-178C §3.2). 32 tiles ≈ 32 × 2.42 MiB
// ≈ 78 MiB raw — bounded enough for an embedded device.
inline constexpr std::uint32_t kMaxHgtTiles  = 32;

// Pre-baked 128×128 downsample of each HGT tile, computed once at
// load time. Used by TerrainMesh::build() to keep per-frame sampling
// cost O(visible_verts) instead of O(visible_verts × HGT_block_size).
inline constexpr std::uint32_t kDownsampleSize   = 128;
inline constexpr std::uint32_t kDownsampleCount = kDownsampleSize * kDownsampleSize;

// A single 1°×1° NASADEM tile. Samples are stored in row-major order
// (north → south, west → east), with row 0 at the northern edge and
// column 0 at the western edge. The origin (southLat, westLon) gives
// the SW corner of the tile in the project convention (north-positive
// latitude, East-positive longitude; matches
// `geometry::kSAFrame{-35, -22, 16, 33}` and the slippy inverse
// projection).
struct HgtTile {
    // South-west corner of the tile, in degrees.
    //   southLat is the southern edge, but the project convention is
    //   north-positive — so for tile "S28E016" the southern edge is
    //   lat = -28, which means southLat = -28.0.  (The "south" of the
    //   tile in the file naming is 28°S = -28° in standard lat.)
    //   We store the original signed latitude so a single formula
    //   works for both hemispheres; see HgtParser::parseFile.
    double      southLatDegSigned = 0.0;   // -90..0 for Southern hemisphere
    double      westLonDeg        = 0.0;   // always 0..180 (East-positive)
    // Row-major grid: row i corresponds to latitude
    //   lat = southLatDegSigned + (1.0 - i / (kHgtGridSide - 1))
    // Column j corresponds to longitude
    //   lon = westLonDeg + j / (kHgtGridSide - 1)
    std::vector<std::int16_t> samples;     // size == kHgtSampleCount
    std::array<std::int16_t, kDownsampleCount> downsampled{};
    bool valid() const noexcept {
        return samples.size() == kHgtSampleCount;
    }
};

// Convert (row, col) to linear index (row-major).
inline std::size_t hgtIndex(std::uint32_t row, std::uint32_t col) noexcept {
    return static_cast<std::size_t>(row) * kHgtGridSide
         + static_cast<std::size_t>(col);
}

} // namespace aviation::terrain
