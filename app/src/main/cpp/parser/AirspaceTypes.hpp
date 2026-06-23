// AirspaceTypes.hpp — typed models for OpenAir airspaces (M3 / Step 3)
//
// Satisfies: V-FR-02 (OpenAir Vector Airspace Renderer — "the plain-text
//            parser must read OpenAir files sequentially, grouping data
//            tokens cleanly into structurally typed models (Class, Name,
//            Floor, Ceiling, Geometry Coordinates).")

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace aviation::parser {

struct Vec2 {
    double lat;
    double lon;
};

struct Airspace {
    char                  classCode = '\0';   // e.g. 'R', 'P', 'Q', 'CTR'
    std::string           name;
    double                floorM   = 0.0;     // metres above reference
    double                ceilingM = 0.0;     // metres above reference
    std::vector<Vec2>     polygon;            // ordered vertices
};

// Hard upper bounds (DO-178C §3.2). The embedded OpenAir file holds 316
// airspaces in this dataset; the bound is set well above to leave headroom.
constexpr std::uint32_t kMaxAirspaces        = 1'000;
constexpr std::uint32_t kMaxAirspaceVertices = 32'768;
constexpr std::size_t   kLineBufBytes        = 512;

} // namespace aviation::parser