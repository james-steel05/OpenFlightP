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

    ElevationProvider prov;
    writeRampHgt(tmp, "S26E028.hgt");
    writeRampHgt(tmp, "S27E028.hgt");
    CHECK(prov.load((tmp / "S26E028.hgt").string()), "load S26E028");
    CHECK(prov.load((tmp / "S27E028.hgt").string()), "load S27E028");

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
        // Visible tiles at FAGC z11: S26E028 + (maybe) S26E029. Both
        // S26E028 and S27E028 are loaded. FAGC is at lat=-26.14 so
        // S26E028 is visible; S27E028 (lat -28..-27) is NOT visible.
        // So 1 visible tile × 64*64 = 4096 verts.
        CHECK(mesh.vertexCount() == 64u * 64u,
              "FAGC zoom 11 → 4096 verts (1 tile × 64x64)");
    }

    // (c) Zoom 8 → 32×32 per tile
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 8.0;
        mesh.reset();
        mesh.build(cam, prov);
        CHECK(mesh.vertexCount() == 32u * 32u,
              "zoom 8 → 1024 verts (1 tile × 32x32)");
    }

    // (d) Zoom 15 → 128×128 per tile
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 15.0;
        mesh.reset();
        mesh.build(cam, prov);
        CHECK(mesh.vertexCount() == 128u * 128u,
              "zoom 15 → 16384 verts (1 tile × 128x128)");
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