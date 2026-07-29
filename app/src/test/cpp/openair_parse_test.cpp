// openair_parse_test.cpp — host-side verification of OpenAir parser + tessellation
//
// Parses a hand-rolled OpenAir snippet, asserts the expected token counts
// survive the parser, and triangulates the polygon to confirm the
// tessellator and the parser agree on the same Airspace model.

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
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

    // ---- Real asset smoke test -----------------------------------
    //
    // Adds an informational dump of the classCode histogram for the
    // bundled ZA-airspaces.txt asset. Not a pass/fail check — the
    // dump helps diagnose the "opaque beige on fresh install" user
    // report by confirming the parser produces a sensible class
    // distribution (no surprises like every record getting class='\0').
    // The path is hard-coded to the repo layout because this test
    // is only run from the developer machine.
    {
        const char* kAssetPath =
            "C:/Development/OpenFlightP/app/src/main/assets/ZA-airspaces.txt";
        std::ifstream f(kAssetPath, std::ios::binary);
        if (f.is_open()) {
            std::ostringstream ss;
            ss << f.rdbuf();
            const std::string realText = ss.str();
            const auto real =
                OpenAirParser::parseString(realText);
            std::map<char, int> hist;
            int zeroPoly = 0;
            for (const auto& rec : real) {
                ++hist[rec.classCode];
                if (rec.polygon.empty()) ++zeroPoly;
            }
            std::fprintf(stdout,
                "openair_parse_test: real-asset dump — %zu airspaces from "
                "%zu bytes\n", real.size(), realText.size());
            for (const auto& kv : hist) {
                std::fprintf(stdout, "  class='%c'  count=%d\n",
                    kv.first == 0 ? '?' : kv.first,
                    kv.second);
            }
            std::fprintf(stdout,
                "  zero-poly records: %d\n", zeroPoly);
            if (hist.count('\0') > 0 && hist['\0'] == (int)real.size()) {
                std::fprintf(stderr,
                    "WARN: every real-airspace record has classCode='\\0' "
                    "— class mapping would default to grey\n");
            }
        }
    }

    std::fprintf(stdout, "openair_parse_test: all checks passed\n");
    return 0;
}
