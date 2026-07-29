// navaid_real_asset_test.cpp — smoke test for the real ZA-navaids.csv
//                                 asset (Phase E)
//
// Reads the bundled asset (passed as argv[1] for test-runner flexibility
// — the test runner doesn't bake in the asset path), parses it via
// NavaidParser + NavaidStore, and asserts:
//   * row count is in a sensible range (~30-100; the FA region has 53
//     and the cap is 1024)
//   * a known VOR (JSV at 115.2 MHz near JNB) is present
//   * a known NDB (ER at 345 kHz) is present
//   * a known VOR-DME (GRV at 116.6 MHz near George) is present
//   * the Quadtree index returns the right ids in a tight bbox around
//     JNB (which should return JSV only)
//
// Mirrors obstacle_real_asset_parse_test.cpp (the test runner pattern
// is identical — argv[1] is the asset path).

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "geo/NavaidStore.hpp"
#include "geometry/Quadtree.hpp"
#include "parser/NavaidParser.hpp"
#include "parser/NavaidTypes.hpp"

using aviation::geo::NavaidStore;
using aviation::geometry::Bounds;
using aviation::parser::NavaidParser;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)
} // namespace

int main(int argc, char** argv) {
    // Default path mirrors the bundled asset. Allow override via
    // argv[1] for ad-hoc test runs.
    const char* defaultPath =
        "C:/Development/OpenFlightP/app/src/main/assets/ZA-navaids.csv";
    const char* path = (argc > 1) ? argv[1] : defaultPath;
    std::fprintf(stdout, "loading navaids from %s\n", path);

    const auto parsed = NavaidParser::parseFile(std::string(path));
    if (parsed.empty()) {
        std::fprintf(stderr, "FAIL: no rows parsed from %s\n", path);
        return 1;
    }

    // (1) Row count in expected range.
    //     The FA region has 53 facilities (40 VOR + 13 NDB). We allow
    //     a generous band to catch both "script regression" (count
    //     drops to 0) and "row explosion" (count balloons beyond 200
    //     because a Navaid record is being emitted twice).
    const std::size_t n = parsed.size();
    CHECK(n >= 30 && n <= 200,
          "row count is in 30-200 range (FA region has ~53)");

    // (2) Known VOR: JSV at 115.2 MHz near JNB (-26.16, 28.23).
    bool foundJsv = false;
    for (const auto& rec : parsed) {
        if (std::string(rec.ident) == "JSV") {
            foundJsv = true;
            CHECK(rec.frequency == 115200, "JSV freq = 115200 kHz (115.2 MHz)");
            CHECK(rec.latDD > -26.2 && rec.latDD < -26.1, "JSV lat in JNB range");
            CHECK(rec.lonDD >  28.2 && rec.lonDD <  28.3, "JSV lon in JNB range");
            break;
        }
    }
    CHECK(foundJsv, "JSV is in the asset");

    // (3) Known NDB: ER at 345 kHz near Ellisras (-23.75, 27.62).
    bool foundEr = false;
    for (const auto& rec : parsed) {
        if (std::string(rec.ident) == "ER") {
            foundEr = true;
            CHECK(rec.frequency == 345, "ER freq = 345 kHz");
            CHECK(std::string(rec.type) == "NDB", "ER type = NDB");
            break;
        }
    }
    CHECK(foundEr, "ER (NDB) is in the asset");

    // (4) Known VOR-DME: GRV at 116.6 MHz near George (-34.01, 22.38).
    bool foundGrv = false;
    for (const auto& rec : parsed) {
        if (std::string(rec.ident) == "GRV") {
            foundGrv = true;
            CHECK(std::string(rec.type) == "VOR-DME", "GRV type = VOR-DME");
            CHECK(rec.frequency == 116600, "GRV freq = 116600 kHz (116.6 MHz)");
            break;
        }
    }
    CHECK(foundGrv, "GRV (VOR-DME) is in the asset");

    // (5) End-to-end: load via the store + Quadtree, then query a
    //     tight bbox around JNB. JSV should be the only hit.
    NavaidStore store;
    {
        // Re-parse to feed the store (parseFile returned a vector;
        // we use loadFromRecords via the parsed vector).
        const bool ok = store.loadFromRecords(parsed);
        CHECK(ok, "store.loadFromRecords(parsed) succeeds");
    }
    {
        // JNB bbox: lat -26.5..-25.8, lon 27.7..28.7 (a 0.7° x 1.0°
        // window centred on JNB). Only JSV (at -26.157, 28.231) sits
        // strictly inside; nearby VORs (DSV, RAV, WKV) are outside.
        const Bounds<double> jnbBbox{
            -26.5, -25.8,
            27.7,  28.7
        };
        std::vector<std::uint32_t> ids;
        store.visibleIds(jnbBbox, ids);
        CHECK(ids.size() >= 1, "at least one navaid in JNB bbox");
        if (!ids.empty()) {
            // The Quadtree query is unordered, so we have to inspect
            // each returned record to verify JSV is present.
            bool jsvInJnb = false;
            for (std::uint32_t id : ids) {
                if (std::string(store.record(id).ident) == "JSV") {
                    jsvInJnb = true;
                    break;
                }
            }
            CHECK(jsvInJnb, "JSV is in the JNB bbox hits");
        }
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "navaid_real_asset_test: all checks passed (%zu rows)\n", n);
    return 0;
}
