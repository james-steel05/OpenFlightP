// Camera.cpp — projection math + visible-tile picker (Step 8)
//
// Satisfies: requirements_spec.md §3.2 (Bounded Execution Loops)

#include "geo/Camera.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace aviation::geo {

namespace {
constexpr double kPi = 3.14159265358979323846;

// Slippy-map: world coords in [0, 1] at integer zoom z.
// x in [0, 1] left-to-right; y in [0, 1] top-to-bottom (north at y=0).
// North-positive lat/lon (matches `geometry::kSAFrame{-35, -22, 16, 33}`).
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

namespace {

// Lat/lon of the top-left corner of a slippy-map tile at (x, y_slippy, z).
// `y_slippy` is the top-down slippy y (y=0 at the north). Returns
// (lat, lon) in north-positive degrees (the project convention matching
// `kSAFrame` and all slippy-map math).
std::pair<double, double> tileLatLonSlippy(std::uint32_t x, std::uint32_t ySlippy,
                                           int z) noexcept {
    const double n = std::pow(2.0, z);
    const double lonDeg = static_cast<double>(x) / n * 360.0 - 180.0;
    const double latRad = std::atan(std::sinh(kPi * (1.0 - 2.0 *
                                   static_cast<double>(ySlippy) / n)));
    return { latRad * 180.0 / kPi, lonDeg };
}

} // namespace

aviation::geometry::Bounds<double> Camera::visibleBbox() const noexcept {
    std::array<storage::TileKey, 16> tiles{};
    std::size_t n = 0;
    visibleTiles(tiles, n);
    if (n == 0) {
        // Degenerate — return a zero-area bbox at the camera center.
        return aviation::geometry::Bounds<double>{lat, lat, lon, lon};
    }
    const int z = static_cast<int>(tiles[0].z);
    const long nTiles = static_cast<long>(std::pow(2.0, z));
    // Initialise with the first tile's top-left corner, then walk all
    // tiles and union their top-left + bottom-right corners.
    //
    // Note: the project convention (matching AirspaceStore::kSAFrame,
    // AirspaceRenderer::kFrameMinLat) is north-positive lat/lon. The
    // brief's comment about "negate the lat" was a red herring — the
    // existing convention already aligns with the raw slippy inverse,
    // so we use the math output directly.
    double minLat = 0.0, maxLat = 0.0;
    double minLon = 0.0, maxLon = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& k = tiles[i];
        // MBTiles y (bottom-up) -> slippy y (top-down).
        const std::uint32_t yTop = static_cast<std::uint32_t>(nTiles - 1) - k.y;
        // Top-left (north-west) corner lat/lon.
        const auto [tlLat, tlLon] = tileLatLonSlippy(k.x, yTop, z);
        // Bottom-right (south-east) corner lat/lon: same tile, y+1, x+1.
        const auto [brLat, brLon] = tileLatLonSlippy(
            static_cast<std::uint32_t>(k.x + 1),
            static_cast<std::uint32_t>(yTop + 1),
            z);
        if (i == 0) {
            minLat = tlLat; maxLat = tlLat;
            minLon = tlLon; maxLon = tlLon;
        }
        if (tlLat < minLat) minLat = tlLat;
        if (brLat < minLat) minLat = brLat;
        if (tlLat > maxLat) maxLat = tlLat;
        if (brLat > maxLat) maxLat = brLat;
        if (tlLon < minLon) minLon = tlLon;
        if (brLon < minLon) minLon = brLon;
        if (tlLon > maxLon) maxLon = tlLon;
        if (brLon > maxLon) maxLon = brLon;
    }
    return aviation::geometry::Bounds<double>{minLat, maxLat, minLon, maxLon};
}

// Step 12 — worldToScreen projection.
//
// Projects (lat, lon) to viewport-pixel coords (sx, sy) by computing the
// slippy-map world delta from the camera center, scaling by the standard
// 256 px per tile, then optionally rotating by `headingOffsetRad` around
// the viewport centre. Used by:
//   - OwnshipTracker::applyToCamera (Task 2) to decide whether to snap
//     recenter.
//   - OwnshipRenderer::drawFrame (Task 6) to position the chevron.
//
// Task 3 placeholder uses a `kTilesAcross = 4.0` approximation (matching
// the existing visibleTiles 4×4 layout at zoom <= 13). Task 4 will refine
// this with a precision derivation from visibleTiles().
void Camera::worldToScreen(double lat, double lon,
                           double& outSx, double& outSy) const noexcept {
    if (width == 0u || height == 0u) {
        outSx = 0.0;
        outSy = 0.0;
        return;
    }
    // Tile-grid world coords at integer zoom floor(zoom).
    int zi = static_cast<int>(zoom);
    if (zi < 0)  zi = 0;
    if (zi > 30) zi = 30; // avoid shift overflow
    const double scale = static_cast<double>(1ULL << zi);

    double wx = 0.0, wy = 0.0;
    double camWx = 0.0, camWy = 0.0;
    worldCoords(lat, lon, wx, wy);
    worldCoords(this->lat, this->lon, camWx, camWy);

    // Pixel scale: at integer zoom zi, the world is scale tiles wide.
    // Each tile is 256 px on screen; the camera width spans some number
    // of tiles. Without visibleTiles here, use the documented 4-tile-wide
    // approximation (matches visibleTiles' 4x4 layout at zoom <= 13).
    constexpr double kTileSizePx  = 256.0;
    constexpr double kTilesAcross = 4.0;
    const double pxPerTileGridUnit = scale * kTileSizePx / kTilesAcross;

    const double dxPx = (wx - camWx) * pxPerTileGridUnit;
    const double dyPx = (wy - camWy) * pxPerTileGridUnit; // y grows down

    outSx = static_cast<double>(width)  / 2.0 + dxPx;
    outSy = static_cast<double>(height) / 2.0 + dyPx;

    // Apply heading-up rotation around viewport centre.
    if (headingOffsetRad != 0.0) {
        const double cx = static_cast<double>(width)  / 2.0;
        const double cy = static_cast<double>(height) / 2.0;
        const double rx = outSx - cx;
        const double ry = outSy - cy;
        const double c = std::cos(-headingOffsetRad);
        const double s = std::sin(-headingOffsetRad);
        const double rrx = c * rx - s * ry;
        const double rry = s * rx + c * ry;
        outSx = cx + rrx;
        outSy = cy + rry;
    }
}

void Camera::setHeadingOffsetDeg(double headingDeg) noexcept {
    constexpr double kPi = 3.14159265358979323846;
    headingOffsetRad = headingDeg * (kPi / 180.0);
}

} // namespace aviation::geo