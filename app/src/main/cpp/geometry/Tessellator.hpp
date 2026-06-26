// Tessellator.hpp — Mapbox Earcut wrapper for OpenAir polygons (M3 / Step 4)
//
// Satisfies: V-FR-02 ("Polygons must be processed into non-overlapping
//            triangle strips or lists using a native, header-only
//            implementation of the Earcut algorithm.")
//
// Bounded by kMaxAirspaceVertices (32 768) from parser/AirspaceTypes.hpp.
// Triangulation is one-shot at engine startup / file-load, not per-vertex
// in the render loop, so the temporary std::vector allocation is
// acceptable (DO-178C §3.1).

#pragma once

#include <cstdint>
#include <vector>

#include "parser/AirspaceTypes.hpp"

namespace aviation::geometry {

class Tessellator {
public:
    Tessellator() = delete;

    // Triangulate a single airspace polygon. Returns an empty vector on
    // a polygon with fewer than 3 vertices. Indices reference vertices
    // in the input order; the caller is expected to stream them along
    // with the original lat/lon pairs to the GPU.
    //
    // Earcut 2.2.4 API: a single-arg template<Polygon> earcut() that
    // expects Polygon = iterable of rings, Ring = iterable of points,
    // Point = coordinate-pair container.
    static std::vector<std::uint32_t> triangulate(
        const aviation::parser::Airspace& a) noexcept;

    // Flat (x, y) float buffer of the triangulated polygon, useful for
    // direct upload to GL_FLOAT vertex attributes. Length is
    // 2 * triangulate(a).size() floats.
    static std::vector<float> triangulateFlat(
        const aviation::parser::Airspace& a) noexcept;
};

} // namespace aviation::geometry
