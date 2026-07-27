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
// slippy inverse projection). The default values place the camera on
// Hartbeespoort, South Africa (-25.7333, 27.8833).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "geometry/Quadtree.hpp"
#include "storage/TileTypes.hpp"

namespace aviation::geo {

struct Camera {
    double         lat   = -25.7333;   // Hartbeespoort, South Africa
    double         lon   =  27.8833;
    double         zoom  = 10.0;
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

    // Visible tile set — exactly 25 entries (5x5) at all zooms. The
    // grid is centred on the camera so the renderer can stretch it
    // uniformly to fill the viewport without sub-tile camera offset.
    // `out` is filled; `n` is the count actually populated (25). The
    // Y-axis flip for MBTiles is applied here.
    static constexpr std::size_t kMaxVisibleTiles = 25;
    void visibleTiles(std::array<storage::TileKey, kMaxVisibleTiles>& out,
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
    // by the engine to project lat/lon back to viewport pixels.
    // Honours headingOffsetRad
    // so the chevron stays axis-aligned when the world is rotated under it.
    void worldToScreen(double lat, double lon,
                       double& outSx, double& outSy) const noexcept;

    // Cone-only forward projection. Same projection contract as
    // worldToScreen, but rotates the slippy delta by -headingOffsetRad
    // BEFORE applying the per-axis aspect correction (`scale*w/4` vs
    // `scale*h/4`). On a non-square viewport, worldToScreen's
    // aspect-then-rotate ordering makes the left/right cone edges
    // unequal because the per-axis scales are different; rotate-first
    // keeps the corners mirror-symmetric across screen-Y and the
    // per-axis aspect scaling preserves that mirror. Used exclusively
    // by ConeOverlayView's projector via Engine::latLonToScreenIsotropic.
    // Honours headingOffsetRad in the same sense as worldToScreen.
    void worldToScreenIsotropic(double lat, double lon,
                                double& outSx, double& outSy) const noexcept;

    // Project (lat, lon) -> camera-relative clip-space coords (cx, cy).
    // Mirrors the projection the tile renderer uses: 4 world tile-grid
    // units at integer zoom z span clip width 2 (the full viewport).
    // World overlays (airspaces, obstacles) call this so they
    // stay aligned with the tile map as the camera pans/zooms. Honours
    // `headingOffsetRad` so all world layers (tiles, airspaces,
    // obstacles) rotate together as a single world in
    // heading-up mode. The tile renderer inlines the same math for
    // perf (per-corner worldCoords would be wasted work) — keep that
    // inline copy in sync with this one.
    void worldToClip(double lat, double lon,
                     double& outCx, double& outCy) const noexcept;

    // Set heading-up rotation from a heading in degrees. 0 deg = north up,
    // 90 deg = east up, etc. Internally converts to radians.
    void setHeadingOffsetDeg(double headingDeg) noexcept;

    // Inverse projection: viewport pixel (sx, sy) -> lat/lon.
    // Inverts worldToScreen so callers can convert a screen tap back to
    // geographic coordinates (used by the regional-download bounding-box).
    // Honours headingOffsetRad: the inverse rotation is applied when the
    // world is in heading-up mode so the returned lat/lon matches the
    // geographic north-south axis.
    void screenToLatLon(double sx, double sy,
                        double& outLat, double& outLon) const noexcept;

    // Apply a screen-pixel scroll to the camera. dxPx / dyPx are the
    // raw Android pixel deltas (positive = right/down in screen space).
    // "Content follows finger": the camera moves OPPOSITE to the finger
    // — right drag -> lon decreases, down drag -> lat decreases.
    //
    // The Y path multiplies by cos(camLat) to correct for Mercator
    // compression: 1 px of vertical screen movement at lat L covers
    // 1/cos(L) more degrees of lat than 1 px at the equator, because
    // the slippy-y axis is compressed by Mercator at higher latitudes.
    // Without this factor, vertical panning at mid/high latitudes
    // moves the camera too far and the ownship icon appears to drift
    // on the Y axis as the camera moves.
    //
    // The X path uses `scale * width / 4` and the Y path uses
    // `scale * height / 4` as the px-per-slippy-unit factors. The
    // per-axis split is what keeps the icon and the world content
    // (tiles, airspaces, obstacles) at the same screen Y on
    // a non-square viewport — a single value (the pre-fix
    // `scale * width / 4` for both axes) caused the icon to drift
    // off the GPS on the map during vertical panning.
    //
    // Clamps lat to (-85, 85) and wraps lon to (-180, 180). No-op if
    // width == 0 (camera not yet sized) or zoom is out of range.
    void applyPixelScroll(double dxPx, double dyPx) noexcept;
};

inline constexpr double kMinZoom = 5.0;
inline constexpr double kMaxZoom = 15.0;

} // namespace aviation::geo
