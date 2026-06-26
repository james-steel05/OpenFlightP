// obstacle_color_test.cpp — Step 10
//
// Substring type->color mapping for obstacles. Verifies the priority
// order documented in the spec (tower > monopole > wind > antenna >
// mast > pole > chimney > building > power/pylon > default).
//
// The SACAA dataset has 170+ distinct type strings (e.g. "Tower
// (Lattice)", "Mast / Pole", "TREE TOWER"). Case-insensitive substring
// matching handles the long tail; this test pins the priority order
// so a refactor that changes it must update the test.

#include <cstdio>
#include <string>

#include "geo/ObstacleStore.hpp"

using aviation::geo::obstacleColor;
using aviation::geo::Rgba8;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

#define CHECK_RGBA(actual, er, eg, eb, ea, msg) \
    do { \
        if ((actual).r != (er) || (actual).g != (eg) || \
            (actual).b != (eb) || (actual).a != (ea)) { \
            std::fprintf(stderr, "FAIL: %s expected (%u,%u,%u,%u) got (%u,%u,%u,%u)\n", \
                msg, (er), (eg), (eb), (ea), \
                (actual).r, (actual).g, (actual).b, (actual).a); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

int main() {
    // Direct key matches (any case).
    CHECK_RGBA(obstacleColor("Tower"),          220, 0,   220, 255, "tower magenta");
    CHECK_RGBA(obstacleColor("Monopole"),       255, 160, 0,   255, "monopole amber");
    CHECK_RGBA(obstacleColor("Wind Turbine"),   0,   255, 100, 255, "wind green");
    CHECK_RGBA(obstacleColor("Antenna"),        0,   200, 255, 255, "antenna cyan");
    CHECK_RGBA(obstacleColor("Mast"),           255, 80,  0,   255, "mast orange");
    CHECK_RGBA(obstacleColor("Pole"),           180, 180, 180, 255, "pole grey");
    CHECK_RGBA(obstacleColor("Chimney"),        120, 80,  40,  255, "chimney brown");
    CHECK_RGBA(obstacleColor("Building"),       100, 100, 100, 255, "building dark grey");
    CHECK_RGBA(obstacleColor("Pylon"),          255, 255, 0,   255, "pylon yellow");
    CHECK_RGBA(obstacleColor("Power Plant"),    255, 255, 0,   255, "power yellow");
    CHECK_RGBA(obstacleColor("Transmission Line"), 255, 255, 0, 255, "transmission yellow");

    // Case-insensitive.
    CHECK_RGBA(obstacleColor("TOWER"),          220, 0,   220, 255, "TOWER uppercase");
    CHECK_RGBA(obstacleColor("tower"),          220, 0,   220, 255, "tower lowercase");
    CHECK_RGBA(obstacleColor("MaSt"),           255, 80,  0,   255, "MaSt mixed case");

    // Substring precedence (order matters). Spec: tower > monopole > wind
    // > antenna > mast > pole > chimney > building > power/pylon > default.
    // The first matching key wins.
    CHECK_RGBA(obstacleColor("Tower (Lattice)"), 220, 0,   220, 255, "Tower (Lattice) -> tower (tower before monopole)");
    CHECK_RGBA(obstacleColor("Mast / Pole"),     255, 80,  0,   255, "Mast / Pole -> mast (mast before pole)");
    CHECK_RGBA(obstacleColor("Pole (Monopole)"), 255, 160, 0,   255, "Pole (Monopole) -> monopole (monopole before pole)");
    CHECK_RGBA(obstacleColor("Wind Mast"),       0,   255, 100, 255, "Wind Mast -> wind (wind before mast)");
    CHECK_RGBA(obstacleColor("Mast (Antenna)"),  255, 80,  0,   255, "Mast (Antenna) -> mast (mast before antenna)");

    // Empty / unknown / whitespace.
    CHECK_RGBA(obstacleColor(""),                255, 255, 255, 255, "empty -> white default");
    CHECK_RGBA(obstacleColor("Other"),           255, 255, 255, 255, "Other -> white default");
    CHECK_RGBA(obstacleColor("Tree"),            255, 255, 255, 255, "Tree -> white default (no key)");
    CHECK_RGBA(obstacleColor("Crane"),           255, 255, 255, 255, "Crane -> white default");
    CHECK_RGBA(obstacleColor("Solar"),           255, 255, 255, 255, "Solar -> white default");
    CHECK_RGBA(obstacleColor("  "),              255, 255, 255, 255, "whitespace -> white default");

    // Trailing whitespace tolerance.
    CHECK_RGBA(obstacleColor("Tower "),          220, 0,   220, 255, "Tower with trailing space -> tower");
    CHECK_RGBA(obstacleColor("Mast\r\n"),        255, 80,  0,   255, "Mast with trailing CRLF -> mast");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "obstacle_color_test: all checks passed\n");
    return 0;
}