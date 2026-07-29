// airspace_color_test.cpp — pure color-mapping test for AirspaceRenderer
// (Step 9 / Task 3).
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Verifies the class-coded RGBA table used to tint airspaces on the
// tile map. This is the host-only path; the GL draw body is exercised
// on-device in Task 6.

#include <cstdio>

#include "geo/AirspaceRenderer.hpp"

using aviation::geo::airspaceFillColor;
using aviation::geo::airspaceOutlineColor;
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
    // Per-class RGB palette chosen by the project owner; alpha is
    // fixed at kFillAlpha=32 for the translucent fill and at 255 for
    // the solid outline (alpha assignments live in AirspaceRenderer
    // itself, separate from the per-class palette).
    CHECK_RGBA(airspaceFillColor('A'),  229, 57,  53,  32, "A fill (red)");
    CHECK_RGBA(airspaceFillColor('B'),   25, 118, 210, 32, "B fill (dark blue)");
    CHECK_RGBA(airspaceFillColor('C'),  156, 39,  176, 32, "C fill (deep purple)");
    CHECK_RGBA(airspaceFillColor('D'),    3, 169, 244, 32, "D fill (light blue)");
    CHECK_RGBA(airspaceFillColor('T'),  186, 104, 200, 32, "T fill (lavender / TMA)");
    CHECK_RGBA(airspaceFillColor('R'),  139, 0,   0,   32, "R fill (dark red)");
    CHECK_RGBA(airspaceFillColor('P'),  229, 57,  53,  32, "P fill (red)");
    CHECK_RGBA(airspaceFillColor('Q'),  245, 124, 0,   32, "Q fill (orange)");
    CHECK_RGBA(airspaceFillColor('G'),  104, 159, 56,  32, "G fill (olive green)");
    CHECK_RGBA(airspaceFillColor('W'),  180, 180, 180, 32, "W fill (grey)");
    CHECK_RGBA(airspaceFillColor('?'),  180, 180, 180, 32, "? default grey");
    CHECK_RGBA(airspaceFillColor('Z'),  180, 180, 180, 32, "Z default grey");

    CHECK_RGBA(airspaceOutlineColor('A'), 229, 57,  53,  255, "A outline");
    CHECK_RGBA(airspaceOutlineColor('B'),  25, 118, 210, 255, "B outline");
    CHECK_RGBA(airspaceOutlineColor('C'), 156, 39,  176, 255, "C outline");
    CHECK_RGBA(airspaceOutlineColor('D'),   3, 169, 244, 255, "D outline");
    CHECK_RGBA(airspaceOutlineColor('R'), 139, 0,   0,   255, "R outline");
    CHECK_RGBA(airspaceOutlineColor('P'), 229, 57,  53,  255, "P outline");
    CHECK_RGBA(airspaceOutlineColor('Q'), 245, 124, 0,   255, "Q outline");
    CHECK_RGBA(airspaceOutlineColor('?'), 180, 180, 180, 255, "? default outline");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "airspace_color_test: all checks passed\n");
    return 0;
}
