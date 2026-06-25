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
    CHECK_RGBA(airspaceFillColor('R'),    220, 0,   220, 64, "R fill");
    CHECK_RGBA(airspaceFillColor('P'),    255, 0,   0,   64, "P fill");
    CHECK_RGBA(airspaceFillColor('Q'),    255, 255, 0,   64, "Q fill");
    CHECK_RGBA(airspaceFillColor('A'),    0,   200, 255, 64, "A fill");
    CHECK_RGBA(airspaceFillColor('D'),    0,   200, 255, 64, "D fill");
    // OpenAir class 'G' (glider / prohibited). The brief's spec table
    // lists "GP=orange" but the OpenAir `AC` line stores a single char
    // (line[3]), and C++ multi-char literal `'GP'` truncates to 'P' on
    // little-endian targets — the test below exercises the actual
    // single-char class code the parser produces.
    CHECK_RGBA(airspaceFillColor('G'),    255, 140, 0,   64, "G fill");
    CHECK_RGBA(airspaceFillColor('W'),    180, 180, 180, 64, "W fill");
    CHECK_RGBA(airspaceFillColor('?'),    180, 180, 180, 64, "? default grey");
    CHECK_RGBA(airspaceFillColor('Z'),    180, 180, 180, 64, "Z default grey");

    CHECK_RGBA(airspaceOutlineColor('R'), 220, 0,   220, 255, "R outline");
    CHECK_RGBA(airspaceOutlineColor('P'), 255, 0,   0,   255, "P outline");
    CHECK_RGBA(airspaceOutlineColor('Q'), 255, 255, 0,   255, "Q outline");
    CHECK_RGBA(airspaceOutlineColor('A'), 0,   200, 255, 255, "A outline");
    CHECK_RGBA(airspaceOutlineColor('?'), 180, 180, 180, 255, "? default outline");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "airspace_color_test: all checks passed\n");
    return 0;
}
