// WebMercator.hpp — Slippy Map (XYZ) tile-coord helpers (M2 / Step 5)
//
// Satisfies: H-FR-01 ("The system must accept a geographical bounding
//            box, calculate intersecting tile coordinates for zoom
//            levels 5 through 11").
//
// All inputs are WGS84 decimal degrees with the project convention
// (north-positive latitude, East-positive longitude). Conversion to
// Web Mercator uses EPSG:3857 formulas; the result is integer tile
// coordinates (x, y) in the standard XYZ / Slippy Map space where
//   x ∈ [0, 2^z - 1]
//   y ∈ [0, 2^z - 1]
// with y = 0 at the top (north). MBTiles tile_row storage flips this.

#pragma once

#include <cstdint>
#include <utility>

namespace aviation::geometry {

class Mercator {
public:
    Mercator() = delete;

    // Convert WGS84 (lat, lon) in degrees to Slippy Map tile coordinates
    // at integer zoom level `z`. Output (x, y) is clamped to the valid
    // tile range [0, 2^z - 1] so out-of-frame inputs do not produce
    // negative or out-of-range coordinates.
    static std::pair<std::uint32_t, std::uint32_t>
    deg2num(double latDeg, double lonDeg, int z) noexcept;

    // Inverse of deg2num — returns the (lat, lon) of the **north-west**
    // corner of the tile at (x, y, z). Used to verify a bounding box
    // maps to the expected tiles without doing actual tile math.
    static std::pair<double, double>
    num2deg(std::uint32_t x, std::uint32_t y, int z) noexcept;

    // Tile-coordinate count along one axis at zoom z: 2^z, clamped to
    // a safe ceiling so callers can use it as a loop bound.
    static std::uint32_t axisExtent(int z) noexcept;
};

} // namespace aviation::geometry