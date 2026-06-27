// terrain_downsampled_lookup_test.cpp — host-side verification of
// ElevationProvider::queryElevationFromDownsampled().
//
// Step 11 review C2: the pre-baked 128×128 downsample was previously
// dead data — ElevationProvider::queryElevation() always ran the full
// 3601×3601 bilinear path. queryElevationFromDownsampled is the new
// O(1)-per-vertex path that TerrainMesh::build uses.
//
// Test plan:
//   1. Load a synthetic HGT with a known constant elevation (say 100 m)
//      so every downsampled cell equals 100 m.
//   2. Assert queryElevationFromDownsampled returns 100 at:
//      - the NW corner of the tile (lat = south+1, lon = west)
//      - the centre of the tile (lat = south+0.5, lon = west+0.5)
//      - the SE corner of the tile (lat = south, lon = west+1)
//   3. Load a tile with one row of kHgtNoData and verify that
//      queryElevationFromDownsampled returns NaN at the matching
//      cell.
//   4. Query outside the loaded tile bounds → NaN.
//   5. Empty provider → NaN.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

#include "terrain/ElevationProvider.hpp"
#include "terrain/HgtParser.hpp"
#include "terrain/HgtTypes.hpp"

using aviation::terrain::ElevationProvider;
using aviation::terrain::HgtParser;
using aviation::terrain::kHgtFileBytes;
using aviation::terrain::kHgtNoData;
using aviation::terrain::kHgtSampleCount;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n",                          \
                         __FILE__, __LINE__, msg);                            \
            std::exit(1);                                                    \
        }                                                                     \
    } while (0)

namespace fs = std::filesystem;

// Write one big-endian int16 to a binary stream. The NASADEM HGT
// format is big-endian on disk; if we wrote native (little-endian)
// values the parser's bswap16 would invert them. Mirrors the byte
// packing in hgt_parser_test.cpp's writeRampHgt.
static void writeBe16(std::ofstream& f, std::int16_t v) {
    const std::uint16_t u = static_cast<std::uint16_t>(v);
    const char hi = static_cast<char>((u >> 8) & 0xFF);
    const char lo = static_cast<char>(u & 0xFF);
    f.put(hi);
    f.put(lo);
}

// Write a synthetic 3601×3601 HGT with a constant elevation. Each
// sample is written as big-endian int16. Returns the path.
static std::string writeConstantHgt(const fs::path& dir,
                                    const std::string& name,
                                    std::int16_t value) {
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    for (std::uint32_t i = 0; i < kHgtSampleCount; ++i) {
        writeBe16(f, value);
    }
    return p.string();
}

// Write a synthetic all-NoData 3601×3601 HGT. Each sample is the
// kHgtNoData sentinel (-32768). The downsample of an all-NoData
// tile is itself all-NoData, so the nearest-neighbour lookup
// returns NaN everywhere.
static std::string writeNoDataHgt(const fs::path& dir,
                                  const std::string& name) {
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    for (std::uint32_t i = 0; i < kHgtSampleCount; ++i) {
        writeBe16(f, kHgtNoData);
    }
    return p.string();
}

int main() {
    fs::path tmp = fs::temp_directory_path() /
                   ("terrain_downsampled_lookup_test_" +
                    std::to_string(::getpid()));
    fs::create_directories(tmp);
    struct Cleanup {
        fs::path p;
        ~Cleanup() { std::error_code ec; fs::remove_all(p, ec); }
    } cleanup{tmp};

    // ------------------------------------------------------------------
    // (a) Empty provider → NaN
    // ------------------------------------------------------------------
    {
        ElevationProvider prov;
        const double e = prov.queryElevationFromDownsampled(-26.5, 28.5);
        CHECK(std::isnan(e), "empty provider returns NaN");
    }

    // ------------------------------------------------------------------
    // (b) Constant-elevation tile: every downsampled cell is the same.
    //     Tile name "S26E028" → southLat = -26.0, westLon = 28.0.
    //     Tile spans lat [-26, -25], lon [28, 29].
    // ------------------------------------------------------------------
    writeConstantHgt(tmp, "S26E028.hgt", 100);
    {
        ElevationProvider prov;
        CHECK(prov.load((tmp / "S26E028.hgt").string()), "load S26E028");

        // NW corner: lat = -25 (north edge), lon = 28 (west edge).
        // Downsampled cell = downsampled[0 * 128 + 0].
        {
            const double e = prov.queryElevationFromDownsampled(-25.0, 28.0);
            CHECK(!std::isnan(e), "NW corner is not NaN");
            CHECK(std::fabs(e - 100.0) < 1e-6, "NW corner == 100");
        }

        // Centre: lat = -25.5, lon = 28.5. The 0.5/1.0 * 127 ≈ 63.5
        // cell coordinate rounds to 64 (half-up). Cell [64, 64] in
        // a constant-100 tile is 100.
        {
            const double e = prov.queryElevationFromDownsampled(-25.5, 28.5);
            CHECK(!std::isnan(e), "centre is not NaN");
            CHECK(std::fabs(e - 100.0) < 1e-6, "centre == 100");
        }

        // SE corner: the findTile predicate is `lat >= south && lat <= north
        // && lon >= west && lon < east`, so the east edge lon=29.0 is
        // strictly OUT of this tile (it belongs to the next lon tile).
        // Pick the strictly-inside point (lat = -26, lon = 28.9999) so
        // the SE downsample cell (row 127, col 127) is queried.
        {
            const double e = prov.queryElevationFromDownsampled(-26.0, 28.9999);
            CHECK(!std::isnan(e), "SE corner is not NaN");
            CHECK(std::fabs(e - 100.0) < 1e-6, "SE corner == 100");
        }

        // Inside the tile, not on a cell boundary: lat = -25.25,
        // lon = 28.25. cell coords: row = (1 - (-25.25 - -26)/1) * 127
        // = 0.75 * 127 = 95.25 → rounds to 95. col = 0.25 * 127 = 31.75
        // → 32. Both cells are 100.
        {
            const double e = prov.queryElevationFromDownsampled(-25.25, 28.25);
            CHECK(!std::isnan(e), "off-centre is not NaN");
            CHECK(std::fabs(e - 100.0) < 1e-6, "off-centre == 100");
        }
    }

    // ------------------------------------------------------------------
    // (c) All-NoData tile: every downsampled cell is kHgtNoData so the
    //     nearest-neighbour lookup returns NaN.
    // ------------------------------------------------------------------
    writeNoDataHgt(tmp, "S27E028.hgt");
    {
        ElevationProvider prov;
        CHECK(prov.load((tmp / "S27E028.hgt").string()), "load NoData S27E028");
        const double e = prov.queryElevationFromDownsampled(-26.5, 28.5);
        CHECK(std::isnan(e), "all-NoData tile returns NaN");
    }

    // ------------------------------------------------------------------
    // (d) Out-of-bounds query: point outside the loaded tile (lat = -10)
    //     → NaN (findTile returns nullptr).
    // ------------------------------------------------------------------
    {
        ElevationProvider prov;
        CHECK(prov.load((tmp / "S26E028.hgt").string()), "load S26E028 (re-load)");
        const double e = prov.queryElevationFromDownsampled(-10.0, 28.5);
        CHECK(std::isnan(e), "out-of-bounds returns NaN");
    }

    // ------------------------------------------------------------------
    // (e) Tile-bucket edge: a point exactly on the tile boundary (one
    //     tile's north edge is the next tile's south edge). For
    //     "S26E028" the south edge is lat = -26; findTile's predicate
    //     is `latSigned >= south && latSigned <= north`, so lat = -26.0
    //     is in-bounds and returns 100. A point at lat = -25.999 (still
    //     in [-26, -25]) also returns 100.
    // ------------------------------------------------------------------
    {
        ElevationProvider prov;
        CHECK(prov.load((tmp / "S26E028.hgt").string()), "load S26E028 (edge)");
        const double south = prov.queryElevationFromDownsampled(-26.0, 28.5);
        CHECK(!std::isnan(south), "south edge is in-bounds");
        CHECK(std::fabs(south - 100.0) < 1e-6, "south edge == 100");
    }

    std::printf("PASS terrain_downsampled_lookup_test\n");
    return 0;
}