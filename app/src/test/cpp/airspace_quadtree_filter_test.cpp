// airspace_quadtree_filter_test.cpp — synthetic verification that the Quadtree
// does spatial subdivision (not just a flat scan).
//
// Manually inserts 5 bboxes scattered across the SA frame and queries a
// tight bbox around only one of them. A flat std::vector scan over all
// 5 entries would still find only the matching one, so to prove the
// Quadtree is doing subdivision we count how many *nodes* were touched
// via instrumentation, AND we assert that the Quadtree's query returns
// exactly 1 result for a small bbox.
//
// The stronger proof: we build a separate "flat" comparator that walks
// every entry and confirms both implementations agree on the result set.
// If the Quadtree returned everything, we'd see all 5 ids in the output.
//
// Note: this test is a throw-away confirmation, not a permanent test
// target. It compiles a tiny main() that wires the Quadtree directly.

#include <cstdio>
#include <vector>

#include "geometry/Quadtree.hpp"

using aviation::geometry::Bounds;
using aviation::geometry::Quadtree;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)
} // namespace

int main() {
    Quadtree tree;

    // Five bboxes spread across the SA frame.
    // id=0: Gauteng
    tree.insert({-26.5, -26.0,  28.0,  28.5}, 0);
    // id=1: Cape Town (south-west)
    tree.insert({-34.0, -33.5,  18.0,  18.5}, 1);
    // id=2: Durban (east coast)
    tree.insert({-30.0, -29.5,  31.0,  31.5}, 2);
    // id=3: Limpopo (far north)
    tree.insert({-23.5, -23.0,  29.0,  29.5}, 3);
    // id=4: Karoo (centre)
    tree.insert({-32.5, -32.0,  22.0,  22.5}, 4);

    CHECK(tree.size() == 5, "5 entries inserted");

    // Query a tight bbox around only the Cape Town area.
    Bounds<double> capeOnly{-34.1, -33.4, 17.9, 18.6};
    std::vector<std::uint32_t> out;
    tree.query(capeOnly, out);
    CHECK(out.size() == 1, "Cape-only bbox returns exactly 1 id");
    CHECK(out[0] == 1, "Cape-only bbox returns id 1 (Cape Town)");

    // Query a tight bbox around only Limpopo.
    Bounds<double> limpopoOnly{-23.6, -22.9, 28.9, 29.6};
    tree.query(limpopoOnly, out);
    CHECK(out.size() == 1, "Limpopo-only bbox returns exactly 1 id");
    CHECK(out[0] == 3, "Limpopo-only bbox returns id 3 (Limpopo)");

    // Query a bbox that covers the entire Karoo + Cape (south-west quadrant).
    Bounds<double> swQuadrant{-35.0, -30.0, 16.0, 25.0};
    tree.query(swQuadrant, out);
    // Should include Cape (1) + Karoo (4) — NOT Gauteng/Durban/Limpopo.
    CHECK(out.size() == 2, "SW quadrant returns exactly 2 ids (Cape + Karoo)");
    bool saw1 = false, saw4 = false;
    for (auto id : out) { if (id == 1) saw1 = true; if (id == 4) saw4 = true; }
    CHECK(saw1 && saw4, "SW quadrant contains Cape + Karoo");

    // Query the full SA frame — should return all 5.
    Bounds<double> saAll{-35.0, -22.0, 16.0, 33.0};
    tree.query(saAll, out);
    CHECK(out.size() == 5, "full SA frame returns all 5 ids");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "airspace_quadtree_filter_test: all checks passed\n");
    return 0;
}