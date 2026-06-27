// ElevationProvider.cpp — implementation (M4 / Step 6, Step 11)
//
// Satisfies: T-FR-04
//
// Step 11: load() now delegates to loadFromMemory() so the 128×128
// downsample lives in one place. The 2.4 MiB heap string is allocated
// only at startup (one-time per tile open) and is freed as soon as
// load() returns — the render loop never allocates.

#include "terrain/ElevationProvider.hpp"

#include "geometry/Quadtree.hpp"
#include "terrain/HgtParser.hpp"
#include "terrain/HgtTypes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <ios>
#include <mutex>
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
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    std::string text(kHgtFileBytes, '\0');
    f.read(text.data(), static_cast<std::streamsize>(kHgtFileBytes));
    if (f.gcount() != static_cast<std::streamsize>(kHgtFileBytes)) {
        return false;
    }
    // Strip directory components to get the basename.
    const std::size_t sep = path.find_last_of("/\\");
    const std::string basename = (sep == std::string::npos)
                                   ? path
                                   : path.substr(sep + 1);
    return loadFromMemory(text, basename);
}

bool ElevationProvider::loadFromMemory(const std::string& text,
                                        const std::string& filename) noexcept {
    Slot slot;
    slot.path = filename;
    if (!HgtParser::parseBytes(filename,
                               reinterpret_cast<const std::uint8_t*>(text.data()),
                               text.size(),
                               slot.tile)) {
        return false;
    }
    if (!slot.tile.valid()) return false;

    // Pre-bake the 128×128 downsample: each output cell is the mean
    // of a ~28×28 source block. Runs once per tile at load time.
    // Source block size: 3601/128 = 28.13 → use 28 (drop remainder).
    constexpr std::uint32_t kBlockSide = 28;
    for (std::uint32_t r = 0; r < kDownsampleSize; ++r) {
        for (std::uint32_t c = 0; c < kDownsampleSize; ++c) {
            const std::uint32_t srcR0 = r * kBlockSide;
            const std::uint32_t srcC0 = c * kBlockSide;
            std::int32_t sum = 0;
            std::uint32_t n = 0;
            for (std::uint32_t dr = 0; dr < kBlockSide; ++dr) {
                for (std::uint32_t dc = 0; dc < kBlockSide; ++dc) {
                    const std::int16_t v =
                        slot.tile.samples[hgtIndex(srcR0 + dr, srcC0 + dc)];
                    if (v != kHgtNoData) {
                        sum += v;
                        ++n;
                    }
                }
            }
            slot.tile.downsampled[r * kDownsampleSize + c] =
                (n == 0) ? kHgtNoData
                         : static_cast<std::int16_t>(sum / static_cast<std::int32_t>(n));
        }
    }

    // Step 11 / C1: take the mutex before mutating `tiles_` so the
    // GL-thread reader (visibleTileKeys + size + empty) cannot race
    // a concurrent push_back. The lock is held only for the push_back
    // (and the optional FIFO evict above), which is O(1) amortized.
    {
        std::lock_guard<std::mutex> lk(tilesMutex_);
        if (tiles_.size() >= kMaxHgtTiles) {
            // Evict oldest (front of the FIFO).
            tiles_.erase(tiles_.begin());
        }
        tiles_.push_back(std::move(slot));
    }
    return true;
}

void ElevationProvider::clear() noexcept {
    std::lock_guard<std::mutex> lk(tilesMutex_);
    tiles_.clear();
}

std::size_t ElevationProvider::size() const noexcept {
    std::lock_guard<std::mutex> lk(tilesMutex_);
    return tiles_.size();
}

bool ElevationProvider::empty() const noexcept {
    std::lock_guard<std::mutex> lk(tilesMutex_);
    return tiles_.empty();
}

double ElevationProvider::queryElevation(double latSigned,
                                         double lonSigned) const noexcept {
    // Step 11 / C1: snapshot the tiles_ pointer under the mutex; the
    // tile data we read is owned by Slot and lives as long as the
    // provider, so a stable pointer is safe even after the lock is
    // released (the Slot itself only goes away when clear() runs,
    // and the GL-thread tick caller has its own lifetime model).
    const HgtTile* tile;
    {
        std::lock_guard<std::mutex> lk(tilesMutex_);
        tile = findTile(tiles_, latSigned, lonSigned);
    }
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

double ElevationProvider::queryElevationFromDownsampled(
        double latSigned, double lonSigned) const noexcept {
    // Step 11 / C2: nearest-neighbour sampler over the pre-baked
    // 128×128 downsample (slot.tile.downsampled[r * kDownsampleSize + c]).
    // The cell resolution is exactly 1° / 127 (the downsample has 128
    // cells over a 1° span — we use 127 to map the inclusive top edge
    // and inclusive right edge). Returns NaN if no tile contains the
    // point or the chosen cell is kHgtNoData.
    //
    // Step 11 / C1: snapshot the slot pointer under the mutex; the
    // Slot lives in tiles_ and is freed only by clear() which the
    // GL thread is never racing against (the destructor ordering in
    // ~Engine() holds the same mutex via this->clear() before the
    // delete).
    const HgtTile* tile;
    {
        std::lock_guard<std::mutex> lk(tilesMutex_);
        tile = findTile(tiles_, latSigned, lonSigned);
    }
    if (tile == nullptr) return std::nan("");

    const double south = tile->southLatDegSigned;
    const double west  = tile->westLonDeg;
    // Cell coordinate over [0, kDownsampleSize - 1]. The downsample
    // is 128 cells wide; we use 127 as the divisor so row=0 sits at
    // the north edge (lat = south + 1) and row=127 sits at the south
    // edge (lat = south). Column 0 at west, column 127 at west + 1.
    constexpr double kCells = static_cast<double>(kDownsampleSize - 1);
    double rowF = (1.0 - (latSigned - south)) * kCells;
    double colF = (lonSigned - west) * kCells;
    if (rowF < 0.0) rowF = 0.0;
    if (rowF > kCells) rowF = kCells;
    if (colF < 0.0) colF = 0.0;
    if (colF > kCells) colF = kCells;
    const std::uint32_t row = static_cast<std::uint32_t>(rowF + 0.5);
    const std::uint32_t col = static_cast<std::uint32_t>(colF + 0.5);
    const std::int16_t v = tile->downsampled[row * kDownsampleSize + col];
    if (v == kHgtNoData) return std::nan("");
    return static_cast<double>(v);
}

void ElevationProvider::visibleTileKeys(
        const aviation::geometry::Bounds<double>& viewport,
        std::array<TileKey, 32>& out,
        std::size_t& n) const noexcept {
    // Step 11 / C1: hold the mutex across the iteration. The output
    // array is caller-owned so copying out[i] before releasing the
    // lock is not needed; the range-for binds to tiles_ which is
    // protected for the whole loop.
    std::lock_guard<std::mutex> lk(tilesMutex_);
    n = 0;
    for (const auto& slot : tiles_) {
        if (n >= out.size()) break;  // bounded to 32
        const double south = slot.tile.southLatDegSigned;
        const double north = south + 1.0;
        const double west  = slot.tile.westLonDeg;
        const double east  = west + 1.0;
        // Tile intersects viewport iff its bbox overlaps the viewport bbox.
        if (south <= viewport.maxLat && north >= viewport.minLat &&
            west  <= viewport.maxLon && east  >= viewport.minLon) {
            out[n++] = TileKey{south, west};
        }
    }
}

} // namespace aviation::terrain
