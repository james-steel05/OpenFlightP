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

void Camera::visibleTiles(std::array<storage::TileKey, kMaxVisibleTiles>& out,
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

    // Compute the per-axis tile radius from the viewport dimensions so
    // the visible-tile set actually covers the screen regardless of zoom.
    // Each tile is 0.5 clip units (= min(width,height)/4 px). On a
    // portrait viewport the vertical extent is the binding constraint.
    // We need (viewportMin / tileSize) tiles to cover the screen, plus
    // a 1-tile margin on each side.
    const long viewportMinAxis = static_cast<long>(
        (width != 0u && height != 0u) ? (width < height ? width : height) : 1080);
    const long tileSizePx = (width < height ? width : height) / 4;
    long radius = (tileSizePx > 0 && viewportMinAxis > 0)
        ? (viewportMinAxis / tileSizePx) / 2 + 1
        : 2;
    if (radius < 1) radius = 1;
    // Cap at 5x5 (kMaxVisibleTiles = 25 → max radius 2).
    if (radius > 2) radius = 2;
    // Cap by world size: never show more than ~25% of the world in one
    // frame. At zoom 5 (nTiles=32) this clamps to a 3x3 grid; at zoom 10
    // (nTiles=1024) the 5x5 cap is the binding constraint.
    const long worldRadius = static_cast<long>(std::sqrt(static_cast<double>(nTiles))) / 2;
    if (radius > worldRadius) radius = worldRadius;
    if (radius < 1) radius = 1;

    for (long dy = -radius; dy <= radius && n < out.size(); ++dy) {
        for (long dx = -radius; dx <= radius && n < out.size(); ++dx) {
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
    std::array<storage::TileKey, aviation::geo::Camera::kMaxVisibleTiles> tiles{};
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
// slippy-map world delta from the camera center, scaling by the
// px-per-world-unit factor that matches the tile/airspace/obstacle
// renderers, then optionally rotating by `headingOffsetRad` around the
// viewport centre. Used by:
//   - OwnshipTracker::applyToCamera to decide whether to snap recenter.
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

    // Pixel-per-world-unit matches the tile/airspace/obstacle renderers.
    // TileRenderer draws each tile in clip space via
    // `kClipPerWorldUnit = scale / 2`; the GL viewport is 2 clip units
    // wide, so 1 clip unit = width/2 px. Combined:
    //   1 world unit  =  scale/2 clip units  =  scale * width / 4 px
    // The previous `scale * 256 / tilesAcross` formula was off by
    // 5x (tilesAcross=5 for the 5x5 visible grid, but the layout
    // makes each tile = width/4 px, not width/5 px), so the chevron
    // drifted at 1/5 the expected speed and looked "stuck at centre"
    // for small pan deltas.
    const double pxPerWorldUnit = scale * static_cast<double>(width) / 4.0;
    const double dxPx = (wx - camWx) * pxPerWorldUnit;
    const double dyPx = (wy - camWy) * pxPerWorldUnit; // y grows down

    outSx = static_cast<double>(width)  / 2.0 + dxPx;
    outSy = static_cast<double>(height) / 2.0 + dyPx;

    // Apply heading-up rotation around viewport centre.
    // Rotating the world by +headingOffsetRad (CCW) is equivalent to
    // rotating the screen point by -headingOffsetRad (CW) around the
    // viewport centre. The chevron follows the heading so it stays
    // axis-aligned with the aircraft even when the map rotates under it.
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

void Camera::screenToLatLon(double sx, double sy,
                            double& outLat, double& outLon) const noexcept {
    if (width == 0u || height == 0u) {
        outLat = 0.0;
        outLon = 0.0;
        return;
    }

    // Step 1: undo the heading-up rotation (if any).
    // worldToScreen rotates by -headingOffsetRad (CW); we rotate by
    // +headingOffsetRad (CCW) to get back to the north-up pixel space.
    double px = sx;
    double py = sy;
    if (headingOffsetRad != 0.0) {
        const double cx = static_cast<double>(width)  / 2.0;
        const double cy = static_cast<double>(height) / 2.0;
        const double rx = px - cx;
        const double ry = py - cy;
        const double c = std::cos(headingOffsetRad);
        const double s = std::sin(headingOffsetRad);
        // Rotate CCW: (rx, ry) -> (c*rx - s*ry, s*rx + c*ry)
        px = cx + c * rx - s * ry;
        py = cy + s * rx + c * ry;
    }

    // Step 2: pixel delta from viewport centre.
    const double dxPx = px - static_cast<double>(width)  / 2.0;
    const double dyPx = py - static_cast<double>(height) / 2.0;

    // Step 3: invert the px-per-world-unit factor from worldToScreen
    // (scale * width / 4) to recover the world-space delta.
    int zi = static_cast<int>(zoom);
    if (zi < 0)  zi = 0;
    if (zi > 30) zi = 30;
    const double scale = static_cast<double>(1ULL << zi);
    const double pxPerWorldUnit = scale * static_cast<double>(width) / 4.0;

    const double dxWorld = dxPx / pxPerWorldUnit;
    const double dyWorld = dyPx / pxPerWorldUnit;

    // Step 4: camera centre world coords + delta -> target world coords.
    double camWx = 0.0, camWy = 0.0;
    worldCoords(lat, lon, camWx, camWy);
    const double wx = camWx + dxWorld;
    const double wy = camWy + dyWorld;

    // Step 5: world coords -> lat/lon via the existing inverse.
    latLon(wx, wy, outLat, outLon);
}

void Camera::applyPixelScroll(double dxPx, double dyPx) noexcept {
    if (width == 0u) {
        // Camera not yet sized; nothing to do.
        return;
    }
    // Match the worldToScreen projection's px-per-slippy-unit factor.
    // Integer zoom z -> scale = 1 << z tiles per world edge; the
    // projection renders 4 tiles across the viewport, so 1 world unit
    // (full slippy [0, 1] range) = scale * width / 4 pixels. Floor the
    // zoom (matches worldCoords + visibleTiles).
    const int zi = static_cast<int>(std::floor(zoom + 1e-9));
    if (zi < 0) return;
    if (zi > 30) return; // avoid shift overflow
    const double scale = static_cast<double>(1ULL << zi);
    const double pxPerSlippyUnit = scale * static_cast<double>(width) / 4.0;

    // Mercator compression: 1 px of vertical screen movement at
    // latitude L covers 1/cos(L) times more degrees of lat than 1 px
    // at the equator. Without the cos(L) factor, a vertical pan at
    // lat=-25.7 (Hartbeespoort) overshoots by ~11% and the ownship
    // icon appears to drift on the Y axis as the camera moves.
    const double cosLat = std::cos(lat * (kPi / 180.0));
    const double safeCosLat = (std::fabs(cosLat) < 1e-6) ? 1e-6 : cosLat;

    // X (lon) is linear in slippy-x; Y (lat) gets the cos(lat) factor.
    // Sign convention = "content follows finger": camera moves
    // OPPOSITE to the finger, so right drag -> lon decreases, down
    // drag -> lat decreases.
    lon += dxPx * 360.0 / pxPerSlippyUnit;
    lat -= dyPx * 360.0 * safeCosLat / pxPerSlippyUnit;

    // Clamp latitude to Mercator valid range; wrap longitude.
    if (lat >  85.0) lat =  85.0;
    if (lat < -85.0) lat = -85.0;
    if (lon >  180.0) lon -= 360.0;
    if (lon < -180.0) lon += 360.0;
}

void Camera::worldToClip(double lat, double lon,
                         double& outCx, double& outCy) const noexcept {
    // Matches the projection TileRenderer uses for its tile quads.
    // Integer zoom z -> the slippy world is `scale = 1 << z` tiles per
    // side. 4 tiles span clip width 2 (the full viewport), so 1 world
    // unit (full world) -> scale/2 clip units. Y is flipped: positive
    // clip y is up, while slippy y grows downward.
    const int zi = static_cast<int>(zoom);
    const int z = (zi < 0) ? 0 : (zi > 30 ? 30 : zi);
    const double scale = static_cast<double>(1ULL << z);
    const double kClipPerWorldUnit = scale / 2.0;

    double wx = 0.0, wy = 0.0;
    double camWx = 0.0, camWy = 0.0;
    worldCoords(lat, lon, wx, wy);
    worldCoords(this->lat, this->lon, camWx, camWy);

    double cx = (wx - camWx) * kClipPerWorldUnit;
    double cy = -(wy - camWy) * kClipPerWorldUnit;

    // Heading-up rotation: rotate the world CCW math by +headingOffsetRad
    // in the y-up clip frame so the aircraft's heading points up on
    // screen. The tile, airspace, obstacle, and terrain renderers all
    // use this projection, so they rotate together as a single world.
    if (headingOffsetRad != 0.0) {
        const double c = std::cos(headingOffsetRad);
        const double s = std::sin(headingOffsetRad);
        const double rcx = c * cx - s * cy;
        const double rcy = s * cx + c * cy;
        cx = rcx;
        cy = rcy;
    }

    outCx = cx;
    outCy = cy;
}

} // namespace aviation::geo
