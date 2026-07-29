// camera_visible_bbox_test.cpp — host-side verification of Camera::visibleBbox.
//
// Satisfies: requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Exercises the new Camera::visibleBbox() method (Step 9 / Task 4) which
// returns the lat/lon bounding box of the visible tile set. The bbox
// bounds the Quadtree query in the airspaces overlay so we don't ask
// "is this airspace visible?" for every airspace in the dataset on every
// frame.

#include <array>
#include <cmath>
#include <cstdio>

#include "geo/Camera.hpp"
#include "geometry/Quadtree.hpp"
#include "storage/TileTypes.hpp"

using aviation::geo::Camera;
using aviation::geometry::Bounds;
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

#define CHECK_NEAR(a, b, eps, msg) \
    do { \
        if (std::fabs((a) - (b)) > (eps)) { \
            std::fprintf(stderr, "FAIL: %s (line %d) %f vs %f\n", \
                msg, __LINE__, (double)(a), (double)(b)); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

int main() {
    Camera c;
    c.lat  = -26.1392;   // FAGC (north-positive convention used by the
                         // slippy math and AirspaceStore::kSAFrame).
    c.lon  =  28.2460;
    c.zoom = 11.0;
    c.width  = 1024;
    c.height = 768;

    // (1) visibleBbox returns a finite, well-formed bbox for the camera.
    const Bounds<double> b = c.visibleBbox();
    CHECK(std::isfinite(b.minLat), "minLat finite");
    CHECK(std::isfinite(b.maxLat), "maxLat finite");
    CHECK(std::isfinite(b.minLon), "minLon finite");
    CHECK(std::isfinite(b.maxLon), "maxLon finite");
    CHECK(b.minLat <= b.maxLat, "minLat <= maxLat");
    CHECK(b.minLon <= b.maxLon, "minLon <= maxLon");

    // (2) The bbox is tight: it must not exceed the SA operational frame
    //     (~lat [-35, -22], lon [16, 33]) and it must be a *fraction* of
    //     the SA frame in both axes (we're zoomed in on FAGC, not the
    //     whole country).
    CHECK(b.minLat > -35.0 - 1e-9 && b.maxLat < -22.0 + 1e-9,
          "bbox stays inside SA lat band");
    CHECK(b.minLon >  16.0 - 1e-9 && b.maxLon <  33.0 + 1e-9,
          "bbox stays inside SA lon band");
    const double latSpanSA = 13.0;   // [-35, -22]
    const double lonSpanSA = 17.0;   // [16, 33]
    const double latSpan = b.maxLat - b.minLat;
    const double lonSpan = b.maxLon - b.minLon;
    CHECK(latSpan < latSpanSA,
          "bbox lat span is a fraction of the SA frame");
    CHECK(lonSpan < lonSpanSA,
          "bbox lon span is a fraction of the SA frame");

    // (3) The bbox contains the camera center (FAGC).
    CHECK(b.contains(c.lat, c.lon),
          "camera center is inside the visible bbox");

    // (4) The bbox derived from visibleBbox is consistent with the bbox
    //     derived directly from visibleTiles: union all top-left +
    //     bottom-right corners of the visible tiles.
    std::array<TileKey, aviation::geo::Camera::kMaxVisibleTiles> tiles{};
    std::size_t tn = 0;
    c.visibleTiles(tiles, tn);
    CHECK(tn == aviation::geo::Camera::kMaxVisibleTiles,
          "visible tiles == kMaxVisibleTiles (5x5)");
    // At zoom 11, 2^11 = 2048. The visible-tile bbox must use only z=11
    // tiles and stay inside the lat/lon range that contains them.
    const double nn = std::pow(2.0, 11);
    // Pick the first tile and compute its top-left corner lat/lon using
    // the standard slippy inverse projection; verify it lies inside `b`.
    const TileKey& k = tiles[0];
    const long nTiles = static_cast<long>(nn);
    // MBTiles y -> slippy y (top-down).
    const std::uint32_t yTop = static_cast<std::uint32_t>(nTiles - 1) - k.y;
    constexpr double kPi = 3.14159265358979323846;
    // Project uses north-positive lat/lon (matches AirspaceStore::kSAFrame).
    const double tlLat = std::atan(std::sinh(kPi * (1.0 - 2.0 * yTop / nn)))
                         * 180.0 / kPi;
    const double tlLon = static_cast<double>(k.x) / nn * 360.0 - 180.0;
    CHECK(b.contains(tlLat, tlLon),
          "first tile's top-left is inside visibleBbox");

    // (4b) Spot-check: also verify the last visible tile's bottom-right
    // corner is inside the bbox (so we exercise the `+1` math).
    const TileKey& kLast = tiles[tn - 1];
    const std::uint32_t yTopLast =
        static_cast<std::uint32_t>(nTiles - 1) - kLast.y;
    const double brLat = std::atan(std::sinh(kPi * (1.0 - 2.0 *
                                  (yTopLast + 1) / nn))) * 180.0 / kPi;
    const double brLon = static_cast<double>(kLast.x + 1) / nn * 360.0 - 180.0;
    CHECK(b.contains(brLat, brLon),
          "last tile's bottom-right is inside visibleBbox");

    // (5) At zoom 11, the bbox should span roughly 5 tiles in each axis
    //     at the equator. The visibleTiles walk is ±2 tiles around the
    //     center, but the walk is bounded to 16 entries — at zoom <= 13
    //     the natural 5x5=25 walk is capped. We just check the bbox is
    //     small but not zero.
    CHECK(latSpan > 0.01, "bbox lat span is non-trivial");
    CHECK(lonSpan > 0.01, "bbox lon span is non-trivial");
    // A 5x5 tile walk at z=11 covers roughly 5 / 2048 * 360 = 0.88
    // degrees of longitude and ~5 / 2048 * 170 = 0.41 degrees of
    // latitude (the world in mercator units). Allow some slack.
    CHECK(lonSpan < 1.5, "bbox lon span is roughly 1 degree");
    CHECK(latSpan < 1.0, "bbox lat span is roughly half a degree");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "camera_visible_bbox_test: all checks passed\n");
    std::fprintf(stdout, "  bbox = (lat [%.4f, %.4f], lon [%.4f, %.4f])\n",
                 b.minLat, b.maxLat, b.minLon, b.maxLon);
    return 0;
}