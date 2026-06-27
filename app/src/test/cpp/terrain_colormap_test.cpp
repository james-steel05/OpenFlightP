// terrain_colormap_test.cpp — host-side verification of the 6-stop
// terrain colormap. The lookup function is the same constexpr that
// the fragment shader's "if/else" string mirrors — both must stay in
// lock-step with the spec table.

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "terrain/TerrainColormap.hpp"
#include "terrain/HgtTypes.hpp"

using aviation::terrain::ColorRgb;
using aviation::terrain::colormapLookup;
using aviation::terrain::kColormapStops;
using aviation::terrain::kHgtNoData;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n",                          \
                         __FILE__, __LINE__, msg);                            \
            std::exit(1);                                                    \
        }                                                                     \
    } while (0)

int main() {
    // (a) kHgtNoData → water blue
    {
        ColorRgb c = colormapLookup(static_cast<float>(kHgtNoData));
        CHECK(std::fabs(c.r - 0.20f) < 1e-6f, "kHgtNoData r");
        CHECK(std::fabs(c.g - 0.40f) < 1e-6f, "kHgtNoData g");
        CHECK(std::fabs(c.b - 0.55f) < 1e-6f, "kHgtNoData b");
    }
    // (b) elevation 250 m → lowland green
    {
        ColorRgb c = colormapLookup(250.0f);
        CHECK(std::fabs(c.r - 0.45f) < 1e-6f, "250 m r");
        CHECK(std::fabs(c.g - 0.65f) < 1e-6f, "250 m g");
        CHECK(std::fabs(c.b - 0.35f) < 1e-6f, "250 m b");
    }
    // (c) elevation 1500 m → mountain brown (boundary, inclusive)
    {
        ColorRgb c = colormapLookup(1500.0f);
        CHECK(std::fabs(c.r - 0.60f) < 1e-6f, "1500 m r");
        CHECK(std::fabs(c.g - 0.50f) < 1e-6f, "1500 m g");
        CHECK(std::fabs(c.b - 0.40f) < 1e-6f, "1500 m b");
    }
    // (d) elevation 2500 m → snow white
    {
        ColorRgb c = colormapLookup(2500.0f);
        CHECK(std::fabs(c.r - 1.00f) < 1e-6f, "2500 m r");
        CHECK(std::fabs(c.g - 1.00f) < 1e-6f, "2500 m g");
        CHECK(std::fabs(c.b - 1.00f) < 1e-6f, "2500 m b");
    }
    // (e) elevation = -32768 (kHgtNoData as elevation) → water blue
    {
        ColorRgb c = colormapLookup(-32768.0f);
        CHECK(std::fabs(c.r - 0.20f) < 1e-6f, "-32768 r");
        CHECK(std::fabs(c.g - 0.40f) < 1e-6f, "-32768 g");
        CHECK(std::fabs(c.b - 0.55f) < 1e-6f, "-32768 b");
    }
    // (f) elevation = 100.0 exactly → lowland green (boundary correctness)
    {
        ColorRgb c = colormapLookup(100.0f);
        CHECK(std::fabs(c.r - 0.45f) < 1e-6f, "100 m r");
        CHECK(std::fabs(c.g - 0.65f) < 1e-6f, "100 m g");
        CHECK(std::fabs(c.b - 0.35f) < 1e-6f, "100 m b");
    }
    // (g) NaN → water blue
    {
        ColorRgb c = colormapLookup(std::nanf(""));
        CHECK(std::fabs(c.r - 0.20f) < 1e-6f, "NaN r");
        CHECK(std::fabs(c.g - 0.40f) < 1e-6f, "NaN g");
        CHECK(std::fabs(c.b - 0.55f) < 1e-6f, "NaN b");
    }
    // (h) kColormapStops has exactly 6 entries
    CHECK(kColormapStops.size() == 6, "kColormapStops has 6 entries");
    std::printf("PASS terrain_colormap_test\n");
    return 0;
}
