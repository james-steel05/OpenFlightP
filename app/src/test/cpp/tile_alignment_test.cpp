// tile_alignment_test.cpp — verify that tiles are aligned with each other
// in clip space. Two adjacent tiles should share a common edge at the
// same clip Y (for horizontal neighbors) or clip X (for vertical).

#include <array>
#include <cmath>
#include <cstdio>

#include "geo/Camera.hpp"
#include "geometry/WebMercator.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::Camera;
using aviation::storage::TileKey;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

namespace aviation::geo {

// Inline a copy of the projection math from TileRenderer::drawFrame so
// we can test it without GL. The formula is:
//   tx = k.x / scale
//   ty = (scale - 1 - k.y) / scale
//   blx = (tx - camWx) * scale/2
//   brx = (tx + 1/scale - camWx) * scale/2
//   bly = -(ty + 1/scale - camWy) * scale/2
//   tly = -(ty - camWy) * scale/2
struct TileClip {
    double blx, bly, brx, bry, tlx, tly, trx, try_;
};

TileClip projectTile(const Camera& cam, TileKey k) {
    const int z = k.z;
    const double scale = static_cast<double>(1ULL << z);
    const double kClipPerWorldUnit = scale / 2.0;
    const double tw = 1.0 / scale;

    double camWx = 0.0, camWy = 0.0;
    cam.worldCoords(cam.lat, cam.lon, camWx, camWy);

    const double tx = static_cast<double>(k.x) / scale;
    const double ty = static_cast<double>(scale - 1 - k.y) / scale;

    TileClip out;
    out.blx = (tx - camWx) * kClipPerWorldUnit;
    out.bly = -(ty + tw - camWy) * kClipPerWorldUnit;
    out.brx = (tx + tw - camWx) * kClipPerWorldUnit;
    out.bry = -(ty + tw - camWy) * kClipPerWorldUnit;
    out.tlx = (tx - camWx) * kClipPerWorldUnit;
    out.tly = -(ty - camWy) * kClipPerWorldUnit;
    out.trx = (tx + tw - camWx) * kClipPerWorldUnit;
    out.try_ = -(ty - camWy) * kClipPerWorldUnit;
    return out;
}

} // namespace aviation::geo

int main() {
    using aviation::geo::projectTile;

    // Test at zoom 10 (FAGC-ish area)
    {
        Camera cam;
        cam.lat = -25.7333;
        cam.lon = 27.8833;
        cam.zoom = 10.0;
        cam.width = 1080;
        cam.height = 2400;

        // Pick two adjacent tiles in the visible 5x5 grid
        const std::uint32_t scale = 1u << 10;  // 1024
        const auto ix = static_cast<std::uint32_t>(
            std::floor((cam.lon + 180.0) / 360.0 * scale));
        const auto iy = static_cast<std::uint32_t>(
            std::floor((0.5 - std::log((1 + std::sin(cam.lat * 3.14159265 / 180.0)) /
                                        (1 - std::sin(cam.lat * 3.14159265 / 180.0))) /
                        (4 * 3.14159265)) * scale));
        const std::uint32_t ty_bot = scale - 1 - iy;
        std::printf("Camera: ix=%u iy=%u, MBTiles center=(%u,%u)\n",
                    ix, iy, ix, ty_bot);

        // Test vertical alignment: tile (ix, ty_bot) and tile (ix, ty_bot-1)
        // South edge of (ix, ty_bot) should equal North edge of (ix, ty_bot-1).
        for (std::uint32_t tx = ix - 1; tx <= ix + 1; ++tx) {
            const auto north = projectTile(cam, aviation::storage::TileKey{10, tx, ty_bot});
            const auto south = projectTile(cam, aviation::storage::TileKey{10, tx, ty_bot - 1});
            // South edge of `north` is its `bly` (and `bry`).
            // North edge of `south` is its `tly` (and `try_`).
            std::printf("  col x=%u: north.bly=%.6f south.tly=%.6f diff=%.9f\n",
                        tx, north.bly, south.tly, north.bly - south.tly);
            CHECK(std::fabs(north.bly - south.tly) < 1e-9, "vertical tile Y alignment");
            CHECK(std::fabs(north.blx - south.tlx) < 1e-9, "vertical tile X alignment (left)");
            CHECK(std::fabs(north.brx - south.trx) < 1e-9, "vertical tile X alignment (right)");
        }

        // Test horizontal alignment: tile (ix, ty_bot) and tile (ix+1, ty_bot)
        // East edge of (ix, ty_bot) should equal West edge of (ix+1, ty_bot).
        for (std::uint32_t ty = ty_bot - 1; ty <= ty_bot + 1; ++ty) {
            const auto west = projectTile(cam, aviation::storage::TileKey{10, ix, ty});
            const auto east = projectTile(cam, aviation::storage::TileKey{10, ix + 1, ty});
            // East edge of `west` is its `brx` (and `trx`).
            // West edge of `east` is its `blx` (and `tlx`).
            std::printf("  row y=%u: west.brx=%.6f east.blx=%.6f diff=%.9f\n",
                        ty, west.brx, east.blx, west.brx - east.blx);
            CHECK(std::fabs(west.brx - east.blx) < 1e-9, "horizontal tile X alignment");
            CHECK(std::fabs(west.bry - east.bly) < 1e-9, "horizontal tile Y alignment (bottom)");
            CHECK(std::fabs(west.try_ - east.tly) < 1e-9, "horizontal tile Y alignment (top)");
        }
    }

    // Test at zoom 11 (different sub-tile offset)
    {
        Camera cam;
        cam.lat = -26.1392;
        cam.lon = 28.2460;
        cam.zoom = 11.0;

        const std::uint32_t scale = 1u << 11;  // 2048
        const auto ix = static_cast<std::uint32_t>(
            std::floor((cam.lon + 180.0) / 360.0 * scale));
        const auto iy = static_cast<std::uint32_t>(
            std::floor((0.5 - std::log((1 + std::sin(cam.lat * 3.14159265 / 180.0)) /
                                        (1 - std::sin(cam.lat * 3.14159265 / 180.0))) /
                        (4 * 3.14159265)) * scale));
        const std::uint32_t ty_bot = scale - 1 - iy;
        std::printf("\nZoom 11: ix=%u iy=%u, MBTiles center=(%u,%u)\n",
                    ix, iy, ix, ty_bot);

        for (std::uint32_t tx = ix - 1; tx <= ix + 1; ++tx) {
            const auto north = projectTile(cam, aviation::storage::TileKey{11, tx, ty_bot});
            const auto south = projectTile(cam, aviation::storage::TileKey{11, tx, ty_bot - 1});
            CHECK(std::fabs(north.bly - south.tly) < 1e-9, "z11 vertical tile Y alignment");
        }
    }

    if (g_failures == 0) {
        std::printf("PASS tile_alignment_test\n");
        return 0;
    }
    std::printf("FAILED %d checks\n", g_failures);
    return 1;
}
