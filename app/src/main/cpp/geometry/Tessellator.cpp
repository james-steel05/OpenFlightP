// Tessellator.cpp — implementation (M3 / Step 4)
//
// Satisfies: V-FR-02

#include "geometry/Tessellator.hpp"

#include <array>
#include <mapbox/earcut.hpp>

namespace aviation::geometry {

namespace {

// Earcut 2.2.4 expects a Polygon type that exposes nested
// Ring::value_type (a Point with util::nth<0/1,Point>::get support).
// std::array<double, 2> satisfies std::tuple_element and std::get, so
// std::vector<std::array<double, 2>> is the most natural single-ring
// input. We always pass a one-ring Polygon (no holes yet).
using EarcutPoint = std::array<double, 2>;
using EarcutRing  = std::vector<EarcutPoint>;
using EarcutPoly  = std::vector<EarcutRing>;

} // namespace

std::vector<std::uint32_t> Tessellator::triangulate(
    const aviation::parser::Airspace& a) noexcept {
    std::vector<std::uint32_t> out;
    const std::size_t n = a.polygon.size();
    if (n < 3) return out;
    if (n > aviation::parser::kMaxAirspaceVertices) {
        return out; // hard cap (DO-178C §3.2)
    }
    EarcutRing ring;
    ring.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        ring.push_back({a.polygon[i].lat, a.polygon[i].lon});
    }
    EarcutPoly poly{ring};
    out = mapbox::earcut<std::uint32_t>(poly);
    return out;
}

std::vector<float> Tessellator::triangulateFlat(
    const aviation::parser::Airspace& a) noexcept {
    std::vector<float> out;
    const std::size_t n = a.polygon.size();
    if (n < 3) return out;
    if (n > aviation::parser::kMaxAirspaceVertices) {
        return out;
    }
    EarcutRing ring;
    ring.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        ring.push_back({a.polygon[i].lat, a.polygon[i].lon});
    }
    EarcutPoly poly{ring};
    const auto idx = mapbox::earcut<std::uint32_t>(poly);
    out.reserve(idx.size() * 2);
    for (std::uint32_t vi : idx) {
        if (vi >= n) continue; // defensive (Earcut always honours bound)
        out.push_back(static_cast<float>(a.polygon[vi].lat));
        out.push_back(static_cast<float>(a.polygon[vi].lon));
    }
    return out;
}

} // namespace aviation::geometry
