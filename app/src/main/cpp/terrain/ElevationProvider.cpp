// ElevationProvider.cpp — implementation (M4 / Step 6)
//
// Satisfies: T-FR-04

#include "terrain/ElevationProvider.hpp"

#include "terrain/HgtParser.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace aviation::terrain {

namespace {

// Select the tile (if any) that contains (lat, lon) in the project
// convention. Returns nullptr if no tile contains the point.
const HgtTile* findTile(const std::vector<ElevationProvider::Slot>& tiles,
                        double latSigned, double lonSigned) noexcept {
    for (const auto& slot : tiles) {
        const double south = slot.tile.southLatDegSigned;
        const double north = south + 1.0;          // 1° tile
        const double west  = slot.tile.westLonDeg;
        const double east  = west  + 1.0;          // 1° tile
        if (latSigned >= south && latSigned <= north &&
            lonSigned >= west  && lonSigned <  east) {
            return &slot.tile;
        }
    }
    return nullptr;
}

// Bilinear interpolation at fractional grid coordinates. Returns NaN
// if any of the four corners is kHgtNoData.
double bilinear(const HgtTile& tile,
                double rowF, double colF) noexcept {
    if (rowF < 0.0) rowF = 0.0;
    if (colF < 0.0) colF = 0.0;
    const double maxR = static_cast<double>(kHgtGridSide - 1);
    const double maxC = static_cast<double>(kHgtGridSide - 1);
    if (rowF > maxR) rowF = maxR;
    if (colF > maxC) colF = maxC;

    const std::uint32_t r0 = static_cast<std::uint32_t>(rowF);
    const std::uint32_t c0 = static_cast<std::uint32_t>(colF);
    const std::uint32_t r1 = std::min(r0 + 1u, kHgtGridSide - 1u);
    const std::uint32_t c1 = std::min(c0 + 1u, kHgtGridSide - 1u);
    const double fr = rowF - static_cast<double>(r0);
    const double fc = colF - static_cast<double>(c0);

    const std::int16_t v00 = tile.samples[hgtIndex(r0, c0)];
    const std::int16_t v01 = tile.samples[hgtIndex(r0, c1)];
    const std::int16_t v10 = tile.samples[hgtIndex(r1, c0)];
    const std::int16_t v11 = tile.samples[hgtIndex(r1, c1)];
    if (v00 == kHgtNoData || v01 == kHgtNoData ||
        v10 == kHgtNoData || v11 == kHgtNoData) {
        return std::nan("");
    }
    const double a = static_cast<double>(v00) * (1.0 - fr)
                   + static_cast<double>(v10) * fr;
    const double b = static_cast<double>(v01) * (1.0 - fr)
                   + static_cast<double>(v11) * fr;
    return a * (1.0 - fc) + b * fc;
}

} // namespace

bool ElevationProvider::load(const std::string& path) noexcept {
    Slot slot;
    slot.path = path;
    if (!HgtParser::parseFile(path, slot.tile)) return false;
    if (!slot.tile.valid()) return false;
    if (tiles_.size() >= kMaxHgtTiles) {
        // Evict oldest (front of the FIFO).
        tiles_.erase(tiles_.begin());
    }
    tiles_.push_back(std::move(slot));
    return true;
}

void ElevationProvider::clear() noexcept {
    tiles_.clear();
}

double ElevationProvider::queryElevation(double latSigned,
                                         double lonSigned) const noexcept {
    const HgtTile* tile = findTile(tiles_, latSigned, lonSigned);
    if (tile == nullptr) return std::nan("");

    // The grid is row-major north → south. Row 0 is the northern
    // edge of the tile (lat = southLatDegSigned + 1.0). Column 0 is
    // the western edge (lon = westLonDeg).
    const double north = tile->southLatDegSigned + 1.0;
    const double rowF =
            (north - latSigned) * static_cast<double>(kHgtGridSide - 1);
    const double colF =
            (lonSigned - tile->westLonDeg)
            * static_cast<double>(kHgtGridSide - 1);
    return bilinear(*tile, rowF, colF);
}

} // namespace aviation::terrain
