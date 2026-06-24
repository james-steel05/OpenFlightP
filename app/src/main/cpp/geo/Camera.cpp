// Camera.cpp — projection math + visible-tile picker (Step 8)
//
// Satisfies: requirements_spec.md §3.2 (Bounded Execution Loops)

#include "geo/Camera.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aviation::geo {

namespace {
constexpr double kPi = 3.14159265358979323846;

// Slippy-map: world coords in [0, 1] at integer zoom z.
// x in [0, 1] left-to-right; y in [0, 1] top-to-bottom (north at y=0).
std::pair<double, double> slippy(double lat, double lon, int z) noexcept {
    const double latRad = lat * kPi / 180.0;
    const double n      = std::pow(2.0, z);
    const double x      = (lon + 180.0) / 360.0 * n;
    const double sinLat = std::sin(latRad);
    double y            = (0.5 - std::log((1.0 + sinLat) / (1.0 - sinLat)) /
                           (4.0 * kPi)) * n;
    // Clamp y to [0, n] so lat near the poles (or Mercator singularities)
    // don't escape the tile grid.
    if (y < 0.0) y = 0.0;
    if (y > n)   y = n;
    return { x / n, y / n };
}

std::pair<double, double> slippyInv(double wx, double wy, int z) noexcept {
    const double n   = std::pow(2.0, z);
    const double x   = wx * n;
    const double y   = wy * n;
    const double lon = x / n * 360.0 - 180.0;
    const double latRad = std::atan(std::sinh(kPi * (1.0 - 2.0 * y / n)));
    return { latRad * 180.0 / kPi, lon };
}
} // namespace

void Camera::worldCoords(double lat, double lon,
                         double& outX, double& outY) const noexcept {
    const double clampedLat = std::min(85.0, std::max(-85.0, lat));
    const int z = static_cast<int>(std::floor(zoom + 1e-9));
    const auto [x, y] = slippy(clampedLat, lon, z);
    outX = x;
    outY = y;
}

void Camera::latLon(double worldX, double worldY,
                    double& lat, double& lon) const noexcept {
    const int z = static_cast<int>(std::floor(zoom + 1e-9));
    const auto [la, lo] = slippyInv(worldX, worldY, z);
    lat = la;
    lon = lo;
}

void Camera::visibleTiles(std::array<storage::TileKey, 16>& out,
                          std::size_t& n) const noexcept {
    n = 0;
    const int z = static_cast<int>(
        std::floor(std::min(kMaxZoom, std::max(kMinZoom, zoom))));
    const double cx     = (lon + 180.0) / 360.0 * std::pow(2.0, z);
    const double sinLat = std::sin(lat * kPi / 180.0);
    const double cy     = (0.5 -
                           std::log((1.0 + sinLat) / (1.0 - sinLat)) /
                           (4.0 * kPi)) *
                          std::pow(2.0, z);
    const long ix = static_cast<long>(std::floor(cx));
    // Y-axis flip: slippy-map y=0 at the north (top); MBTiles tile_row=0
    // at the south (bottom). Compute the integer tile row from the
    // *top-down* y, then negate so the emitted key uses the bottom-up
    // MBTiles convention.
    const long iyTop = static_cast<long>(std::floor(cy));
    const long nTiles = static_cast<long>(std::pow(2.0, z));

    // Walk ±2 (zoom <= 13) or ±4 x ±2 (zoom 14-15). The output buffer
    // is fixed at 16 entries per the header contract, so we cap n at
    // out.size() — at z<=13 the natural walk is 5x5=25 tiles and the
    // extra are simply not emitted (callers see at most 16).
    const long rx = (z >= 14) ? 4 : 2;
    const long ry = 2;
    for (long dy = -ry; dy <= ry && n < out.size(); ++dy) {
        for (long dx = -rx; dx <= rx && n < out.size(); ++dx) {
            long tx = ix + dx;
            long tyTop = iyTop + dy;
            if (tx < 0)       tx = 0;
            if (tx >= nTiles) tx = nTiles - 1;
            if (tyTop < 0)       tyTop = 0;
            if (tyTop >= nTiles) tyTop = nTiles - 1;
            // MBTiles bottom-up: y_bot = (nTiles - 1) - y_top.
            const long ty = (nTiles - 1) - tyTop;
            out[n++] = storage::TileKey{
                static_cast<std::uint8_t>(z),
                static_cast<std::uint32_t>(tx),
                static_cast<std::uint32_t>(ty)
            };
        }
    }
}

} // namespace aviation::geo