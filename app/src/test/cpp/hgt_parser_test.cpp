// hgt_parser_test.cpp — host-side verification of NASADEM HGT parsing
// and bilinear elevation query.
//
// We build a synthetic 3601×3601 .hgt file in a temp dir with a 4×4
// ramp in the NW geographic corner (file samples 0..15) and assert:
//   - HgtParser fills origin (southLat, westLon) from the filename
//   - Big-endian → host byte-swap is correct
//   - ElevationProvider.queryElevation() returns the expected value
//     at the NW corner of the ramp and at the cell centre (where
//     bilinear == average of the four corner samples)
//   - All-kHgtNoData corners propagate NaN
//   - queryElevation returns NaN for points outside the loaded tile
//
// Mirrors the CHECK-macro style of the other host tests — no GoogleTest
// dependency, exits non-zero on first failure pattern.
//
// DEVIATIONS FROM BRIEF (see task-4-report.md for full context):
//   1. Test (3a) coordinates. The brief's "NW corner" query at
//      (lat=-27.9999, lon=16.0001) actually sits near the SOUTHERN
//      edge of the tile (rowF ≈ 3599.6, in the no-data region).
//      The true NW geographic corner is at (lat=-27.0, lon=16.0).
//   2. Test (3b) tolerance. The brief writes `CHECK(e == 2.5, ...)`
//      but the bilinear value comes back as 2.5 - 2.4e-11 because
//      (north - lat) * 3600 accumulates IEEE 754 rounding error from
//      the 0.5/3600 fractional offset. We use fabs(e - 2.5) < 1e-9.
//   3. The brief specifies the canonical 2-digit-lat + 3-digit-lon
//      form "S28E016.hgt" (size 7). The fixed-up parseName now
//      accepts that, and a new check (5) at the bottom of main()
//      exercises it end-to-end. The original check (2) still uses
//      "S28E16" (size 6) so both forms remain covered.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <unistd.h>

#include "terrain/ElevationProvider.hpp"
#include "terrain/HgtParser.hpp"
#include "terrain/HgtTypes.hpp"

using aviation::terrain::ElevationProvider;
using aviation::terrain::HgtParser;
using aviation::terrain::HgtTile;
using aviation::terrain::kHgtNoData;
using aviation::terrain::kHgtGridSide;

namespace {

int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

std::string tmpPath(const char* tag) {
    std::filesystem::path dir;
    try { dir = std::filesystem::temp_directory_path(); }
    catch (...) { dir = std::filesystem::current_path(); }
    // mktemp requires XXXXXX at the END of the template, so the random
    // suffix lands in a unique directory name; the file basename
    // (e.g. "S28E16.hgt") is then placed inside. Embedding the mktemp
    // suffix into the basename directly would corrupt the NASADEM
    // name pattern (HgtParser::parseName looks for E/W three chars
    // from the end of the stem).
    std::string dirTemplate = (dir / "hgt_test_XXXXXX").string();
    for (char& c : dirTemplate) if (c == '\\') c = '/';
    if (mktemp(dirTemplate.data()) == nullptr) { std::perror("mktemp"); std::abort(); }
    std::filesystem::create_directory(dirTemplate);
    return (std::filesystem::path(dirTemplate) / (std::string(tag) + ".hgt")).string();
}

// Remove the temp file and its containing directory. Best-effort —
// a leftover file in %TEMP% is harmless; we don't fail the test.
void cleanupPath(const std::string& filePath) {
    const std::filesystem::path p2(filePath);
    std::remove(p2.string().c_str());
    std::error_code ec;
    std::filesystem::remove(p2.parent_path(), ec);
}

// Serialise a full 3601×3601 big-endian .hgt file. The NW 4×4 block
// of the grid (row 0 cols 0..3, row 1 cols 0..3, row 2 cols 0..3,
// row 3 cols 0..3) carries a ramp 0,1,…,15 in row-major order; the
// rest are kHgtNoData (-32768). Writing the full file exercises
// the real parse path (kHgtFileBytes == 3601²×2) — the parser
// requires this size and will reject a smaller file.
void writeRampHgt(const std::string& path) {
    std::ofstream f(path, std::ios::binary);
    for (std::uint32_t r = 0; r < kHgtGridSide; ++r) {
        for (std::uint32_t c = 0; c < kHgtGridSide; ++c) {
            std::int16_t v = kHgtNoData;
            if (r < 4u && c < 4u) {
                v = static_cast<std::int16_t>(r * 4 + c);
            }
            const std::uint16_t u = static_cast<std::uint16_t>(v);
            const unsigned char hi = static_cast<unsigned char>(u >> 8);
            const unsigned char lo = static_cast<unsigned char>(u & 0xFF);
            f.put(static_cast<char>(hi));
            f.put(static_cast<char>(lo));
        }
    }
}

} // namespace

int main() {
    // (1) Filename → origin: an empty file with the right name is
    // rejected by the reader (size mismatch), but the name parse
    // happens first. We rely on the full ramp-file test below to
    // confirm the origin lands at (south=-28, west=16).
    {
        HgtTile t;
        const std::string p = tmpPath("S28E16");
        std::ofstream(p, std::ios::binary).put(0);
        const bool ok = HgtParser::parseFile(p, t);
        CHECK(!ok, "S28E16 empty file: parseFile returns false");
        cleanupPath(p);
    }

    // (2) Big-endian round-trip + origin parse — write a real file
    // and confirm the read-back samples match the ramp we wrote.
    const std::string p = tmpPath("S28E16");
    writeRampHgt(p);
    HgtTile t;
    CHECK(HgtParser::parseFile(p, t), "parseFile: S28E16 ramp");
    CHECK(t.southLatDegSigned == -28.0, "origin southLat = -28");
    CHECK(t.westLonDeg        ==  16.0, "origin westLon = 16");
    CHECK(t.valid(), "tile is valid (3601*3601 samples)");
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const std::int16_t expected = static_cast<std::int16_t>(r * 4 + c);
            const std::int16_t got = t.samples[static_cast<std::size_t>(r) * kHgtGridSide + c];
            CHECK(got == expected, "ramp cell matches");
        }
    }
    // Spot-check that cells outside the ramp are kHgtNoData.
    CHECK(t.samples[100] == kHgtNoData, "non-ramp cell is no-data");

    // (3) ElevationProvider queries the loaded tile. The ramp sits
    // in the NW 4×4 corner of the file — row 0 (lat=north=-27) and
    // cols 0..3 (lon=west=16..16+3/3600). The four corner samples
    // of the unit cell at the NW are 0, 1, 4, 5.
    ElevationProvider ep;
    CHECK(ep.load(p), "ElevationProvider.load");
    CHECK(ep.size() == 1, "size == 1 after one load");

    // (3a) Exact NW corner of the tile (lat=north, lon=west) — the
    // four bilinear corners collapse onto sample 0 → 0 m.
    {
        const double north = -27.0;
        const double west  =  16.0;
        const double e = ep.queryElevation(north, west);
        CHECK(e == 0.0, "NW corner == 0 m");
    }
    // (3b) Centre of the NW unit cell — bilinear at (rowF≈0.5,
    // colF≈0.5) over samples 0,1,4,5 gives ≈2.5. We compare with
    // a small tolerance (1e-9) rather than == because the rowF/colF
    // fractional offsets carry IEEE 754 rounding error from the
    // (north - lat) * 3600 subtraction; the analytical exact value
    // is 2.5 but the computed value lands at 2.5 - O(1e-11). The
    // brief's literal `== 2.5` would fail for the same reason.
    {
        const double sec = 1.0 / 3600.0;
        const double e = ep.queryElevation(
            -27.0 - 0.5 * sec, 16.0 + 0.5 * sec);
        CHECK(std::fabs(e - 2.5) < 1e-9, "bilinear cell centre == 2.5 m (±1e-9)");
    }
    // (3c) Point well outside the loaded tile → NaN
    {
        const double e = ep.queryElevation(0.0, 0.0);
        CHECK(std::isnan(e), "outside tile returns NaN");
    }
    // (3d) Point inside tile but in the no-data region → NaN
    {
        const double e = ep.queryElevation(-28.0 + 30.0/3600.0,
                                           16.0 + 30.0/3600.0);
        CHECK(std::isnan(e), "no-data cell returns NaN");
    }
    cleanupPath(p);

    // (5) Canonical NASADEM 2+3 form: "S28E016" (size 7 stem). The
    // original Task 4 commit had to use the short "S28E16" form
    // because parseName's old E/W-locating trick failed for size 7.
    // parseName has now been fixed to scan for the E/W character
    // directly, so both forms are accepted. We re-run the full
    // end-to-end flow against a fresh file named "S28E016" to lock
    // that behaviour in.
    {
        const std::string p3 = tmpPath("S28E016");
        writeRampHgt(p3);
        HgtTile t3;
        CHECK(HgtParser::parseFile(p3, t3), "parseFile: S28E016 ramp (2+3 form)");
        CHECK(t3.southLatDegSigned == -28.0, "S28E016 origin southLat = -28");
        CHECK(t3.westLonDeg        ==  16.0, "S28E016 origin westLon = 16");
        CHECK(t3.valid(), "S28E016 tile is valid (3601*3601 samples)");
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                const std::int16_t expected = static_cast<std::int16_t>(r * 4 + c);
                const std::int16_t got = t3.samples[static_cast<std::size_t>(r) * kHgtGridSide + c];
                CHECK(got == expected, "S28E016 ramp cell matches at same index");
            }
        }
        cleanupPath(p3);
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "hgt_parser_test: all checks passed\n");
    return 0;
}
