// airspace_overlap_test.cpp — host-side verification of AirspaceStore bbox queries.
//
// Exercises the three properties the brief calls out:
//   (1) A hand-rolled OpenAIR snippet loads as 3 airspaces.
//   (2) A bbox covering FAGC returns the 2 nearby airspaces.
//   (3) A bbox far from FAGC returns only the FAR-AWAY airspace.
//   (4) A bbox that intersects nothing returns empty.
//   (5) close() resets the store to empty.

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "geo/AirspaceStore.hpp"
#include "geometry/Quadtree.hpp"

using aviation::geo::AirspaceStore;
using aviation::geometry::Bounds;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

// Hand-rolled OpenAIR snippet: 3 airspaces around FAGC, one far away.
const char* kSnippet =
    "AC R\n"
    "AN NEAR-1\n"
    "AH 1500 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 26:08:21 S 028:14:46 E\n"
    "DP 26:08:21 S 028:20:46 E\n"
    "DP 26:14:21 S 028:20:46 E\n"
    "DP 26:14:21 S 028:14:46 E\n"
    "AC P\n"
    "AN NEAR-2\n"
    "AH 5000 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 26:20:00 S 028:30:00 E\n"
    "DP 26:20:00 S 028:40:00 E\n"
    "DP 26:30:00 S 028:40:00 E\n"
    "DP 26:30:00 S 028:30:00 E\n"
    "AC Q\n"
    "AN FAR-AWAY\n"
    "AH 1000 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 33:00:00 S 018:00:00 E\n"
    "DP 33:00:00 S 018:10:00 E\n"
    "DP 33:10:00 S 018:10:00 E\n"
    "DP 33:10:00 S 018:00:00 E\n";
} // namespace

int main() {
    AirspaceStore store;

    // Write the snippet to a temp file and load it.
    const std::string tmpPath = (std::filesystem::temp_directory_path() / "test-snippet.openair").string();
    {
        std::ofstream f(tmpPath, std::ios::binary);
        f << kSnippet;
    }
    CHECK(store.load(tmpPath), "load snippet");
    CHECK(store.size() == 3, "three airspaces parsed");

    // Query a bbox that covers the FAGC region (the two NEAR airspaces).
    Bounds<double> fagcRange{-27.0, -25.5, 27.5, 29.0};
    std::vector<std::uint32_t> visible;
    store.visibleIds(fagcRange, visible);
    CHECK(visible.size() == 2, "two airspaces intersect FAGC bbox");
    // NEAR-1 and NEAR-2 are the two in this bbox.
    std::sort(visible.begin(), visible.end());
    CHECK(visible[0] == 0 && visible[1] == 1, "ids are 0 and 1");

    // Query a bbox that covers the FAR-AWAY region only.
    Bounds<double> farRange{-34.0, -32.5, 17.0, 19.0};
    store.visibleIds(farRange, visible);
    CHECK(visible.size() == 1, "one airspace intersects far bbox");
    CHECK(visible[0] == 2, "id is 2 (FAR-AWAY)");

    // Query a bbox that intersects nothing.
    Bounds<double> emptyRange{0.0, 1.0, 0.0, 1.0};
    store.visibleIds(emptyRange, visible);
    CHECK(visible.empty(), "empty result for non-overlapping bbox");

    store.close();
    CHECK(store.empty(), "store empty after close");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "airspace_overlap_test: all checks passed\n");
    return 0;
}