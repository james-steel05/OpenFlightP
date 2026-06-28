// Camera.hpp — projection math + visible-tile picker (Step 8, Step 12)
//
// Satisfies: requirements_spec.md §3.2 (Bounded Execution Loops)
//
// A pure-math camera for the slippy-map tile pipeline. Owns the four
// fields the rest of the engine treats as the camera state (lat, lon,
// zoom, viewport size) and exposes three projections:
//   - worldCoords: (lat, lon) -> normalized [0,1] tile-grid (x, y)
//   - latLon:      inverse of worldCoords (for picking / hit-testing)
//   - visibleTiles: integer (z, x, y) keys covering the viewport
//
// The Y-axis inversion between slippy-map (top-down, y=0 at the north)
// and MBTiles tile_row (bottom-up) is applied inside `visibleTiles`
// so callers never see it.
//
// Project coordinate convention: north-positive latitude, East-positive
// longitude (matches `geometry::kSAFrame{-35, -22, 16, 33}` and the
// slippy inverse projection). The default values place the camera on FAGC.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "geometry/Quadtree.hpp"
#include "storage/TileTypes.hpp"

namespace aviation::geo {

struct Camera {
    double         lat   = -26.1392;   // FAGC, north-positive (matches kSAFrame)
    double         lon   =  28.2460;
    double         zoom  = 11.0;
    std::uint32_t  width = 0;
    std::uint32_t height = 0;

    // World-space (x, y) in [0, 1] tile-grid coords at integer zoom
    // floor(zoom). Bounded: zoom in [kMinZoom, kMaxZoom]; lat clamped
    // to (-85, 85).
    void worldCoords(double lat, double lon,
                     double& outX, double& outY) const noexcept;

    // Inverse of worldCoords — for picking.
    void latLon(double worldX, double worldY,
                double& lat, double& lon) const noexcept;

    // Visible tile set, bounded to 16 entries (4x4 at zoom <= 13,
    // 8x4 at zoom 14-15). `out` is filled; `n` is the count actually
    // populated (1..16). The Y-axis flip for MBTiles is applied here.
    void visibleTiles(std::array<storage::TileKey, 16>& out,
                      std::size_t& n) const noexcept;

    // Returns the lat/lon bounding box of the visible viewport at integer
    // zoom floor(zoom). Bounds the Quadtree query so we don't ask "is this
    // airspace visible?" for every airspace in the dataset on every frame.
    //
    // Pre-condition: visibleTiles() has been called and `tiles[0..n-1]` is
    // the current visible tile set. The bbox is the union of the lat/lon
    // corners of those tiles.
    //
    // Note: Y-flip is handled inside `tileLatLon` — this method does not
    // apply it. (Step 8 decision: Y-flip is applied at the worldCoords <->
    // tile grid boundary, not at the lat/lon boundary.)
    aviation::geometry::Bounds<double> visibleBbox() const noexcept;

    // Step 12 — ownship projection.
    //
    // Heading-up rotation. In radians. 0 = north-up (default). Positive
    // values rotate the world clockwise so the aircraft heading points up.
    // Set via setHeadingOffsetDeg() from OwnshipTracker.
    double headingOffsetRad = 0.0;

    // Project (lat, lon) -> viewport-pixel coords (sx, sy). Used by
    // OwnshipTracker to decide whether the ownship is on-screen, and
    // by OwnshipRenderer to position the chevron. Honours headingOffsetRad
    // so the chevron stays axis-aligned when the world is rotated under it.
    void worldToScreen(double lat, double lon,
                       double& outSx, double& outSy) const noexcept;

    // Set heading-up rotation from a heading in degrees. 0 deg = north up,
    // 90 deg = east up, etc. Internally converts to radians.
    void setHeadingOffsetDeg(double headingDeg) noexcept;
};

inline constexpr double kMinZoom = 5.0;
inline constexpr double kMaxZoom = 15.0;

} // namespace aviation::geo
