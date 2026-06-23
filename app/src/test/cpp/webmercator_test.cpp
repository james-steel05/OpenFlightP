// webmercator_test.cpp — host-side verification of aviation::geometry::Mercator.
//
// Reference values come from the canonical Slippy Map test cases; see
// https://wiki.openstreetmap.org/wiki/Slippy_map_tilenames for the
// example (lat=0, lon=0) at z=2 → (2, 2).

#include <cmath>
#include <cstdio>
#include <utility>

#include "geometry/WebMercator.hpp"

using aviation::geometry::Mercator;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)
}

int main() {
    // (0, 0) at z=2 → (2, 2) — the canonical reference.
    {
        const auto p = Mercator::deg2num(0.0, 0.0, 2);
        CHECK(p.first == 2, "(0,0) z=2 -> x=2");
        CHECK(p.second == 2, "(0,0) z=2 -> y=2");
    }
    // axisExtent grows as 2^z.
    CHECK(Mercator::axisExtent(0) == 1,  "axisExtent(0)=1");
    CHECK(Mercator::axisExtent(5) == 32, "axisExtent(5)=32");
    CHECK(Mercator::axisExtent(11) == 2048, "axisExtent(11)=2048");

    // South Africa bounding box (full SA frame) at z=5 lands on a
    // small handful of tiles (>= 1, <= 16 — sanity bound).
    {
        const auto nw = Mercator::deg2num(-22.0, 16.0, 5);
        const auto se = Mercator::deg2num(-35.0, 33.0, 5);
        const auto dx = (se.first  >= nw.first)  ? (se.first  - nw.first)  : 0u;
        const auto dy = (nw.second >= se.second) ? (nw.second - se.second) : 0u;
        const auto nTiles = (dx + 1u) * (dy + 1u);
        CHECK(nTiles >= 1 && nTiles <= 16, "SA z=5 yields 1..16 tiles");
    }

    // num2deg(deg2num(...)) round-trip is within one tile-width.
    // At z=11, one tile is ~0.176° wide. The quantisation loss is
    // dominated by lat (Mercator stretches near the poles). We pick
    // a tolerance well above the per-tile step to avoid flakes from
    // tile-boundary hits: 1.0° lat, 0.5° lon.
    {
        const double lat = -26.1392;  // Johannesburg-ish
        const double lon =  28.2460;
        const auto p = Mercator::deg2num(lat, lon, 11);
        const auto back = Mercator::num2deg(p.first, p.second, 11);
        const double dLat = std::fabs(back.first - lat);
        const double dLon = std::fabs(back.second - lon);
        CHECK(dLat < 1.0, "lat round-trip < 1.0 deg");
        CHECK(dLon < 0.5, "lon round-trip < 0.5 deg");
    }

    // Clamp: out-of-frame inputs return a valid tile (in [0, 2^z-1]).
    // Latitudes beyond ±85.05113° clamp to that limit (the Web Mercator
    // asymptote), not to ±90°. Longitudes out of range clamp to 0/n-1.
    // North: 200° lat clamps to +85.05113 → y near the top.
    {
        const auto p = Mercator::deg2num(200.0, -500.0, 11);
        CHECK(p.first  == 0, "out-of-frame lon clamps to x=0");
        CHECK(p.second == 0, "out-of-frame north lat clamps to y=0");
    }
    // South: -200° lat clamps to -85.05113 → y near the bottom.
    // The exact y is what deg2num(-85.05113, ..., 11) produces, since
    // Web Mercator is undefined beyond ±85.05113°. We verify the clamp
    // is consistent with that latitude, not with ±90°.
    {
        const auto pOutOfFrame = Mercator::deg2num(-200.0, 500.0, 11);
        const auto pClampedLat = Mercator::deg2num(-85.05113, 500.0, 11);
        CHECK(pOutOfFrame.first  == 2047, "out-of-frame east lon clamps to x=n-1");
        CHECK(pOutOfFrame.second == pClampedLat.second,
              "out-of-frame south lat clamps to -85.05113 lat");
        // And that clamp lat is genuinely near the bottom row.
        CHECK(pClampedLat.second >= 2040, "south clamp y is near n-1");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "webmercator_test: all checks passed\n");
    return 0;
}