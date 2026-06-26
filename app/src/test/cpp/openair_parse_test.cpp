// openair_parse_test.cpp — host-side verification of OpenAir parser + tessellation
//
// Parses a hand-rolled OpenAir snippet, asserts the expected token counts
// survive the parser, and triangulates the polygon to confirm the
// tessellator and the parser agree on the same Airspace model.

#include <cstdio>
#include <string>

#include "geometry/Tessellator.hpp"
#include "parser/AirspaceTypes.hpp"
#include "parser/OpenAirParser.hpp"

using aviation::geometry::Tessellator;
using aviation::parser::Airspace;
using aviation::parser::OpenAirParser;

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

int main() {
    const std::string text =
        "AC R\n"
        "AN TEST-AREA\n"
        "AH 1500 FT AGL\n"
        "AL 0 FT AGL\n"
        "DP 26:08:21 S 028:14:46 E\n"
        "DP 26:08:21 S 028:20:46 E\n"
        "DP 26:14:21 S 028:20:46 E\n"
        "DP 26:14:21 S 028:14:46 E\n";

    const auto parsed = OpenAirParser::parseString(text);
    CHECK(parsed.size() == 1, "single airspace parsed");
    const Airspace& a = parsed.front();
    CHECK(a.classCode == 'R', "class code captured");
    CHECK(a.name == "TEST-AREA", "name captured");
    CHECK(a.polygon.size() == 4, "four DP vertices captured");
    CHECK(a.ceilingM > a.floorM, "ceiling above floor");

    const auto idx = Tessellator::triangulate(a);
    CHECK(idx.size() == 6, "test airspace triangulates to 6 indices");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "openair_parse_test: all checks passed\n");
    return 0;
}
