// terrain_mesh_build_test.cpp — host-side verification of
// TerrainMesh::build(). Verifies adaptive density, clip-space
// projection, and per-vertex elevation match.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <unistd.h>

#include "geo/Camera.hpp"
#include "geometry/Quadtree.hpp"
#include "terrain/ElevationProvider.hpp"
#include "terrain/HgtParser.hpp"
#include "terrain/HgtTypes.hpp"
#include "terrain/TerrainMesh.hpp"

using aviation::geo::Camera;
using aviation::geometry::Bounds;
using aviation::terrain::ElevationProvider;
using aviation::terrain::TerrainMesh;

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
// format is big-endian on disk; without this packing the parser's
// bswap16 would invert every value (the test ramp would lose its
// meaning).
static void writeBe16(std::ofstream& f, std::int16_t v) {
    const std::uint16_t u = static_cast<std::uint16_t>(v);
    const char hi = static_cast<char>((u >> 8) & 0xFF);
    const char lo = static_cast<char>(u & 0xFF);
    f.put(hi);
    f.put(lo);
}

// Build a synthetic HGT with a known ramp at the NW corner.
// Rows 0..127 cols 0..127 contain elevation = (row + col) * 10 m.
// All other cells are 0. Each sample is written big-endian.
std::string writeRampHgt(const fs::path& dir, const std::string& name) {
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    for (std::uint32_t r = 0; r < aviation::terrain::kHgtGridSide; ++r) {
        for (std::uint32_t c = 0; c < aviation::terrain::kHgtGridSide; ++c) {
            std::int16_t v = 0;
            if (r < 128u && c < 128u) {
                v = static_cast<std::int16_t>((r + c) * 10);
            }
            writeBe16(f, v);
        }
    }
    return p.string();
}

int main() {
    fs::path tmp = fs::temp_directory_path() /
                   ("terrain_mesh_build_test_" + std::to_string(::getpid()));
    fs::create_directories(tmp);
    struct Cleanup {
        fs::path p;
        ~Cleanup() { std::error_code ec; fs::remove_all(p, ec); }
    } cleanup{tmp};

    // Load two HGTs in the SAME lat band (south=-26) but different
    // longitudes: S26E028 (lon 28..29, contains FAGC) and S26E029
    // (lon 29..30, not visible at FAGC z11). Only S26E028 should
    // produce verts, so vert counts are deterministic per zoom.
    ElevationProvider prov;
    writeRampHgt(tmp, "S26E028.hgt");
    writeRampHgt(tmp, "S26E029.hgt");
    CHECK(prov.load((tmp / "S26E028.hgt").string()), "load S26E028");
    CHECK(prov.load((tmp / "S26E029.hgt").string()), "load S26E029");

    TerrainMesh mesh;

    // (a) Empty provider → vertexCount == 0
    {
        ElevationProvider empty;
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 11.0;
        mesh.reset();
        mesh.build(cam, empty);
        CHECK(mesh.vertexCount() == 0, "empty provider returns 0 verts");
        CHECK(mesh.indexCount()  == 0, "empty provider returns 0 indices");
    }

    // (b) Camera at FAGC zoom 11 → 64×64 per tile = 4096 verts/tile
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 11.0;
        mesh.reset();
        mesh.build(cam, prov);
        // Visible tiles at FAGC z11: S26E028 only. Both S26E028 and
        // S26E029 are loaded, but S26E029 (lon 29..30) is east of the
        // FAGC viewport and not visible. So 1 visible tile × 64*64
        // = 4096 verts.
        CHECK(mesh.vertexCount() == 64u * 64u,
              "FAGC zoom 11 → 4096 verts (1 tile × 64x64)");
    }

    // (c) Zoom 8 → 32×32 per tile. At z8 the FAGC viewport is large
    //     enough to cover both S26E028 and S26E029, so 2 tiles × 32×32
    //     = 2048 verts (NOT 1 tile — the visibleBbox at z8 spans the
    //     whole SA frame).
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 8.0;
        mesh.reset();
        mesh.build(cam, prov);
        CHECK(mesh.vertexCount() == 2u * 32u * 32u,
              "zoom 8 → 2048 verts (2 tiles × 32x32)");
    }

    // (d) Zoom 15 → 128×128 per tile. At z15 the viewport is so small
    //     it falls south of S26E028's southern edge (lat=-26), so 0
    //     tiles intersect and 0 verts are produced. The mesh buffer
    //     is pre-allocated; an empty result is a valid early-out.
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 15.0;
        mesh.reset();
        mesh.build(cam, prov);
        CHECK(mesh.vertexCount() == 0u,
              "zoom 15 → 0 verts (viewport south of S26E028)");
    }

    // (e) Vertex clip-space coords are in [-1, +1]
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 11.0;
        mesh.reset();
        mesh.build(cam, prov);
        for (std::size_t i = 0; i < mesh.vertexCount(); ++i) {
            const auto& v = mesh.vertices()[i];
            CHECK(v.clipX >= -1.0f && v.clipX <= 1.0f,
                  "clipX in [-1, +1]");
            CHECK(v.clipY >= -1.0f && v.clipY <= 1.0f,
                  "clipY in [-1, +1]");
        }
    }

    // (f) Per-vertex elevation comes from ElevationProvider::
    //     queryElevationFromDownsampled (Step 11 review C2). The NW
    //     vertex at lat=-25, lon=28 lands in downsampled[0,0], which
    //     averages the 28×28 source block at rows [0..27], cols
    //     [0..27]. The ramp source gives elevation = (r+c)*10 in
    //     those cells, so the mean is:
    //       mean(r+c) for r,c ∈ [0..27] = (27*28/2 + 27*28/2) / 28^2
    //                                  = 378 / 784 (sums) * 2 / 28^2
    //                                  = 27.0  (r+c average)
    //       elevation mean = 27.0 * 10 = 270 m.
    //     (The old bilinear path returned 0 because it sampled the
    //     exact NW corner row=0,col=0. The new path uses the
    //     pre-baked downsample, so the assertion moves to 270 m.)
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 11.0;
        mesh.reset();
        mesh.build(cam, prov);
        const auto& v0 = mesh.vertices()[0];
        CHECK(std::fabs(v0.elevMeters - 270.0f) < 50.0f,
              "NW vertex elevation ≈ 270 m (downsample of NW 28x28 ramp block)");
    }

    // (g) Direct cross-check: mesh vertex elevation equals the
    //     ElevationProvider::queryElevationFromDownsampled value at
    //     the same (lat, lon). This catches any drift between
    //     TerrainMesh::build and the provider's sampler.
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 11.0;
        mesh.reset();
        mesh.build(cam, prov);
        // First vertex is at the NW corner of S26E028 (lat=-25, lon=28).
        const double expected =
            prov.queryElevationFromDownsampled(-25.0, 28.0);
        const auto& v0 = mesh.vertices()[0];
        CHECK(std::fabs(v0.elevMeters -
                        static_cast<float>(expected)) < 1e-3f,
              "v0 matches provider's downsampled query");
    }

    std::printf("PASS terrain_mesh_build_test\n");
    return 0;
}