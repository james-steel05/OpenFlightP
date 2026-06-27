// terrain_visible_tile_keys_test.cpp — host-side verification of
// ElevationProvider::visibleTileKeys().
//
// We synthesise two HGT files in a temp dir covering FAGC area, load
// them, and verify the visible-tile picker returns the right keys at
// several camera positions.
//
// Mirrors the existing hgt_parser_test synthetic-HGT pattern.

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
#include <vector>

#include "geo/Camera.hpp"
#include "geometry/Quadtree.hpp"
#include "terrain/ElevationProvider.hpp"
#include "terrain/HgtParser.hpp"
#include "terrain/HgtTypes.hpp"

using aviation::geo::Camera;
using aviation::geometry::Bounds;
using aviation::terrain::ElevationProvider;
using aviation::terrain::TileKey;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n",                          \
                         __FILE__, __LINE__, msg);                            \
            std::exit(1);                                                    \
        }                                                                     \
    } while (0)

namespace fs = std::filesystem;

// Write a synthetic 3601×3601 HGT with all-zero elevation. Returns the path.
std::string writeSyntheticHgt(const fs::path& dir, const std::string& name) {
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    // 3601 * 3601 samples of 2 bytes = 25,924,802 bytes
    std::vector<std::int16_t> buf(aviation::terrain::kHgtSampleCount, 0);
    f.write(reinterpret_cast<const char*>(buf.data()),
            static_cast<std::streamsize>(buf.size() * 2));
    return p.string();
}

int main() {
    fs::path tmp = fs::temp_directory_path() /
                   ("terrain_visible_tile_keys_test_" +
                    std::to_string(::getpid()));
    fs::create_directories(tmp);
    // RAII cleanup
    struct Cleanup {
        fs::path p;
        ~Cleanup() { std::error_code ec; fs::remove_all(p, ec); }
    } cleanup{tmp};

    ElevationProvider prov;

    // (a) Empty provider → n == 0
    {
        std::array<TileKey, 32> out{};
        std::size_t n = 99;
        Bounds<double> viewport{-26.0, -26.0, 28.0, 28.0};
        prov.visibleTileKeys(viewport, out, n);
        CHECK(n == 0, "empty provider returns n=0");
    }

    // Load two HGTs covering FAGC area.
    writeSyntheticHgt(tmp, "S26E028.hgt");
    writeSyntheticHgt(tmp, "S26E029.hgt");
    CHECK(prov.load((tmp / "S26E028.hgt").string()),
          "load S26E028");
    CHECK(prov.load((tmp / "S26E029.hgt").string()),
          "load S26E029");

    // (b) Camera at FAGC zoom 11: returns 1 key (S26E028 only;
    // S26E029 covers lon 29..30 and FAGC at 28.246 doesn't reach it).
    // NOTE: per HgtParser::parseName, "S26E028" stores southLat=-26.0
    // (not -27.0). The NASADEM tile named "S26E028" spans lat -26..-25.
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 11.0;
        std::array<TileKey, 32> out{};
        std::size_t n = 0;
        Bounds<double> viewport = cam.visibleBbox();
        prov.visibleTileKeys(viewport, out, n);
        CHECK(n == 1, "FAGC zoom 11 returns 1 tile");
        CHECK(out[0].southLat == -26.0 && out[0].westLon ==  28.0,
              "first tile is S26E028");
    }

    // (c) Keys have southLat in [-35, -22] and westLon in [16, 33]
    {
        Camera cam{};
        cam.lat = -26.1392;
        cam.lon =  28.2460;
        cam.zoom = 11.0;
        std::array<TileKey, 32> out{};
        std::size_t n = 0;
        Bounds<double> viewport = cam.visibleBbox();
        prov.visibleTileKeys(viewport, out, n);
        for (std::size_t i = 0; i < n; ++i) {
            CHECK(out[i].southLat >= -35.0 && out[i].southLat <= -22.0,
                  "southLat in SA frame");
            CHECK(out[i].westLon  >=  16.0 && out[i].westLon  <=  33.0,
                  "westLon in SA frame");
        }
    }

    // (d) At zoom 5 (zoomed out, full SA visible) — returns up to 32 keys
    //     BUT only 2 are loaded in this test, so n must be 2.
    {
        Camera cam{};
        cam.lat = -28.5;
        cam.lon =  25.0;
        cam.zoom = 5.0;
        std::array<TileKey, 32> out{};
        std::size_t n = 0;
        Bounds<double> viewport = cam.visibleBbox();
        prov.visibleTileKeys(viewport, out, n);
        CHECK(n == 2, "zoom 5 with 2 loaded tiles returns 2");
    }

    std::printf("PASS terrain_visible_tile_keys_test\n");
    return 0;
}