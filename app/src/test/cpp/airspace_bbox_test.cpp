// airspace_bbox_test.cpp — focused unit test for AirspaceStore::visibleIds.
//
// Exercises the bbox query path end-to-end via the public loadFromText()
// API (the same entry point used by the JNI layer on Android):
//   (1) Construct an in-memory OpenAIR text with 5 small airspaces spread
//       across the SA frame (Gauteng, Cape Town, Durban, Limpopo, Karoo).
//   (2) Call store.loadFromText(text) and verify store.size() == 5.
//   (3) Query a tight bbox around Gauteng and verify it returns exactly
//       the Gauteng airspace (id 0) — not the other four.
//   (4) Query a tight bbox around Cape Town and verify exactly id 1.
//   (5) Query the full SA frame and verify all 5 ids come back.
//   (6) Query a bbox that intersects nothing and verify an empty result.
//   (7) Verify store.empty() flips back to true after close().
//
// The tight regional bboxes are designed so a passing test would fail
// if the Quadtree degenerated into a flat scan that ignored the query
// range (a flat scan over 5 airspaces would return 5 ids for every
// bbox; the test asserts exactly 1 for the regional queries).

#include <algorithm>
#include <cstdio>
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

// Five small airspaces spread across the SA frame. Each ~0.5 deg on a
// side so they don't overlap. Layout:
//   - id=0: Gauteng      (-26.5..-26.0,  28.0..28.5)
//   - id=1: Cape Town    (-34.0..-33.5,  18.0..18.5)
//   - id=2: Durban       (-30.0..-29.5,  31.0..31.5)
//   - id=3: Limpopo      (-23.5..-23.0,  29.0..29.5)
//   - id=4: Karoo        (-32.5..-32.0,  22.0..22.5)
//
// Note: DP coordinates in OpenAIR are "south-positive" by parser
// convention — i.e. "26:08:21 S" means latitude -26.1392 in the
// project's north-positive math convention.
const char* kSnippet =
    "AC R\n"
    "AN GAUTENG\n"
    "AH 1500 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 26:30:00 S 028:00:00 E\n"
    "DP 26:30:00 S 028:30:00 E\n"
    "DP 26:00:00 S 028:30:00 E\n"
    "DP 26:00:00 S 028:00:00 E\n"
    "AC R\n"
    "AN CAPE-TOWN\n"
    "AH 800 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 34:00:00 S 018:00:00 E\n"
    "DP 34:00:00 S 018:30:00 E\n"
    "DP 33:30:00 S 018:30:00 E\n"
    "DP 33:30:00 S 018:00:00 E\n"
    "AC R\n"
    "AN DURBAN\n"
    "AH 1200 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 30:00:00 S 031:00:00 E\n"
    "DP 30:00:00 S 031:30:00 E\n"
    "DP 29:30:00 S 031:30:00 E\n"
    "DP 29:30:00 S 031:00:00 E\n"
    "AC R\n"
    "AN LIMPOPO\n"
    "AH 2000 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 23:30:00 S 029:00:00 E\n"
    "DP 23:30:00 S 029:30:00 E\n"
    "DP 23:00:00 S 029:30:00 E\n"
    "DP 23:00:00 S 029:00:00 E\n"
    "AC R\n"
    "AN KAROO\n"
    "AH 1000 FT AGL\n"
    "AL 0 FT AGL\n"
    "DP 32:30:00 S 022:00:00 E\n"
    "DP 32:30:00 S 022:30:00 E\n"
    "DP 32:00:00 S 022:30:00 E\n"
    "DP 32:00:00 S 022:00:00 E\n";
} // namespace

int main() {
    AirspaceStore store;

    // (1) Load the snippet via the public in-memory API.
    CHECK(store.loadFromText(kSnippet), "loadFromText succeeds");
    CHECK(store.size() == 5, "five airspaces parsed");

    // (2) Tight bbox around Gauteng — must return exactly id 0.
    Bounds<double> gautengOnly{-26.6, -25.9, 27.9, 28.6};
    std::vector<std::uint32_t> visible;
    store.visibleIds(gautengOnly, visible);
    CHECK(visible.size() == 1, "Gauteng-only bbox returns exactly 1 id");
    CHECK(visible[0] == 0, "Gauteng-only bbox returns id 0 (GAUTENG)");

    // (3) Tight bbox around Cape Town — must return exactly id 1.
    Bounds<double> capeOnly{-34.1, -33.4, 17.9, 18.6};
    store.visibleIds(capeOnly, visible);
    CHECK(visible.size() == 1, "Cape-only bbox returns exactly 1 id");
    CHECK(visible[0] == 1, "Cape-only bbox returns id 1 (CAPE-TOWN)");

    // (4) Full SA frame — must return all 5 ids (in some order).
    Bounds<double> saAll{-35.0, -22.0, 16.0, 33.0};
    store.visibleIds(saAll, visible);
    CHECK(visible.size() == 5, "full SA frame returns all 5 ids");
    std::sort(visible.begin(), visible.end());
    CHECK(visible[0] == 0 && visible[1] == 1 && visible[2] == 2 &&
          visible[3] == 3 && visible[4] == 4,
          "ids are 0..4 in sorted order");

    // (5) Bbox that intersects nothing — must return empty.
    Bounds<double> emptyRange{0.0, 1.0, 0.0, 1.0};
    store.visibleIds(emptyRange, visible);
    CHECK(visible.empty(), "empty result for non-overlapping bbox");

    // (6) close() resets the store.
    store.close();
    CHECK(store.empty(), "store empty after close");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "airspace_bbox_test: all checks passed\n");
    return 0;
}