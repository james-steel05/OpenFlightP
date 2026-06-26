// tessellator_test.cpp — host-side verification of aviation::geometry::Tessellator
//
// These checks are deliberately small and dependency-free. We do not link
// GoogleTest; a failed check prints a diagnostic and returns non-zero so
// `ctest` flags it.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "geometry/Tessellator.hpp"
#include "parser/AirspaceTypes.hpp"

using aviation::geometry::Tessellator;
using aviation::parser::Airspace;
using aviation::parser::Vec2;

namespace {

int g_failures = 0;

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

Airspace makeSquare() {
    Airspace a;
    a.classCode = 'R';
    a.name = "FAOR-TMA-A";
    a.floorM = 0.0;
    a.ceilingM = 1500.0;
    a.polygon = {
        {-26.1392, 28.2460},
        {-26.1392, 28.3460},
        {-26.2392, 28.3460},
        {-26.2392, 28.2460},
    };
    return a;
}

Airspace makeConcave() {
    // L-shaped polygon: 6 vertices, 1 concave corner. Earcut on a
    // single-ring polygon with no holes produces (n - 2) * 3 indices.
    Airspace a;
    a.classCode = 'P';
    a.name = "L-CONCAVE";
    a.floorM = 0.0;
    a.ceilingM = 1000.0;
    a.polygon = {
        {0.0, 0.0},
        {0.0, 4.0},
        {2.0, 4.0},
        {2.0, 2.0},
        {4.0, 2.0},
        {4.0, 0.0},
    };
    return a;
}

} // namespace

int main() {
    // (1) Square — Earcut returns 6 indices (2 triangles).
    {
        const auto a = makeSquare();
        const auto idx = Tessellator::triangulate(a);
        CHECK(idx.size() == 6, "square produces 6 indices (2 triangles)");
        const auto flat = Tessellator::triangulateFlat(a);
        CHECK(flat.size() == 12, "square flat buffer has 12 floats");
        for (std::size_t i = 0; i < idx.size(); ++i) {
            CHECK(idx[i] < a.polygon.size(), "square index in range");
        }
    }

    // (2) Concave L — Earcut returns 12 indices (4 triangles).
    {
        const auto a = makeConcave();
        const auto idx = Tessellator::triangulate(a);
        CHECK(idx.size() == 12, "concave L produces 12 indices (4 triangles)");
        const auto flat = Tessellator::triangulateFlat(a);
        CHECK(flat.size() == 24, "concave flat buffer has 24 floats");
        for (std::size_t i = 0; i < idx.size(); ++i) {
            CHECK(idx[i] < a.polygon.size(), "concave index in range");
        }
    }

    // (3) Degenerate (< 3 vertices) — empty result, not a crash.
    {
        Airspace a;
        a.polygon = {{0.0, 0.0}, {1.0, 1.0}};
        const auto idx = Tessellator::triangulate(a);
        CHECK(idx.empty(), "two-vertex polygon returns empty");
    }

    // (4) Determinism — running the same input twice yields identical output.
    {
        const auto a = makeConcave();
        const auto first  = Tessellator::triangulate(a);
        const auto second = Tessellator::triangulate(a);
        CHECK(first == second, "triangulation is deterministic across calls");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "tessellator_test: all checks passed\n");
    return 0;
}
