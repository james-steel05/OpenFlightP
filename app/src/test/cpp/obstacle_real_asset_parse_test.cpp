// obstacle_real_asset_parse_test.cpp — smoke test that the real
// ZA-obstacles.csv asset parses + Quadtree-indexes. Catches
// regressions where the production asset is rejected by the parser
// (encoding, BOM, column drift, malformed lat/lon) without paying
// the NDK round-trip.

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "parser/ObstacleParser.hpp"
#include "geo/ObstacleStore.hpp"
#include "geometry/Quadtree.hpp"

using aviation::geo::ObstacleStore;
using aviation::geometry::Bounds;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <obstacles.csv>\n", argv[0]);
        return 2;
    }
    std::ifstream f(argv[1], std::ios::binary);
    if (!f) {
        std::fprintf(stderr, "could not open %s\n", argv[1]);
        return 2;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string csv = ss.str();
    std::fprintf(stdout, "loaded %zu bytes from %s\n", csv.size(), argv[1]);

    // (1) Direct parse
    const auto parsed = aviation::parser::ObstacleParser::parseString(csv);
    std::fprintf(stdout, "parseString returned %zu records\n", parsed.size());
    CHECK(parsed.size() > 30000, "real asset should yield > 30k rows");

    // (2) Store load
    ObstacleStore store;
    CHECK(store.loadFromText(csv), "loadFromText succeeds on real asset");
    std::fprintf(stdout, "ObstacleStore size after load = %zu\n", store.size());

    // (3) Bbox query at Pretoria — should find at least one obstacle.
    Bounds<double> pretoria{-25.9, -25.5, 28.0, 28.5};
    std::vector<std::uint32_t> ids;
    store.visibleIds(pretoria, ids);
    std::fprintf(stdout, "Pretoria bbox returned %zu ids\n", ids.size());
    CHECK(!ids.empty(), "Pretoria bbox returns at least one obstacle");
    if (!ids.empty()) {
        const auto& rec = store.record(ids[0]);
        std::fprintf(stdout, "first hit: id='%s' type='%s' lat=%.6f lon=%.6f\n",
                     rec.id.c_str(), rec.type.c_str(), rec.latDD, rec.lonDD);
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "obstacle_real_asset_parse_test: all checks passed\n");
    return 0;
}
