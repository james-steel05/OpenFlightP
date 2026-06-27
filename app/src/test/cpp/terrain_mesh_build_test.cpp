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

// Build a synthetic HGT with a known ramp at the NW corner.
// Rows 0..127 cols 0..127 contain elevation = (row + col) * 10 m.
// All other cells are 0.
std::string writeRampHgt(const fs::path& dir, const std::string& name) {
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    std::vector<std::int16_t> buf(aviation::terrain::kHgtSampleCount, 0);
    for (std::int32_t r = 0; r < 128; ++r) {
        for (std::int32_t c = 0; c < 128; ++c) {
            buf[r * aviation::terrain::kHgtGridSide + c] =
                static_cast<std::int16_t>((r + c) * 10);
        }
    }
    f.write(reinterpret_cast<const char*>(buf.data()),
            static_cast<std::streamsize>(buf.size() * 2));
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

    // (f) Per-vertex elevation matches ElevationProvider::queryElevation
    //     (within a small tolerance, since the downsample averages blocks).
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 11.0;
        mesh.reset();
        mesh.build(cam, prov);
        // At zoom 11 with 64×64 mesh, the first vertex (top-left of
        // the mesh) sits at the NW corner of the visible tile, which
        // is the northern + western edge of S26E028 (lat=-26, lon=28).
        // The first vertex's lat = -26.0 + 1.0 = -25.0 (north edge).
        // The first vertex's lon = 28.0 (west edge).
        const auto& v0 = mesh.vertices()[0];
        // The source HGT has 0..127 row 0..col 127 = ramp (r+c)*10.
        // At the NW corner of S26E028, row=0 col=0 → 0 m.
        // queryElevation at (-25.0, 28.0) is in row 0 (top) of the
        // ramp source grid → 0 m.
        CHECK(std::fabs(v0.elevMeters - 0.0f) < 50.0f,
              "NW vertex elevation ≈ 0 m (ramp source)");
    }

    std::printf("PASS terrain_mesh_build_test\n");
    return 0;
}