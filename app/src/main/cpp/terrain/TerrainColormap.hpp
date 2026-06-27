// TerrainColormap.hpp — 6-stop terrain colormap (Step 11)
//
// Satisfies: Step 11 spec §Colormap. Shared by host tests and the
// fragment shader's if/else string. The constants are guaranteed not
// to drift: both consumers read the same `kColormapStops` array.
//
// Boundaries are inclusive at both edges (so 500 m lands in the
// 0..500 m bucket, 1000 m in the 500..1000 m bucket, etc.). NaN and
// kHgtNoData both return the first stop (water blue). Elevation < 0
// also returns water blue (ocean / no-data sentinel).

#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace aviation::terrain {

struct ColorRgb {
    float r;
    float g;
    float b;
};

inline constexpr std::array<ColorRgb, 6> kColormapStops = {{
    {0.20f, 0.40f, 0.55f},  // [0] water / no-data
    {0.45f, 0.65f, 0.35f},  // [1] 0..500 m   lowland green
    {0.70f, 0.65f, 0.45f},  // [2] 500..1000 m highland tan
    {0.60f, 0.50f, 0.40f},  // [3] 1000..1500 m mountain brown
    {0.80f, 0.80f, 0.80f},  // [4] 1500..2000 m high mountain grey
    {1.00f, 1.00f, 1.00f},  // [5] 2000+ m      snow white
}};

inline constexpr ColorRgb colormapLookup(float elevMeters) noexcept {
    if (std::isnan(elevMeters) || elevMeters < 0.0f) {
        return kColormapStops[0];
    }
    if (elevMeters <=  500.0f) return kColormapStops[1];
    if (elevMeters <= 1000.0f) return kColormapStops[2];
    if (elevMeters <= 1500.0f) return kColormapStops[3];
    if (elevMeters <= 2000.0f) return kColormapStops[4];
    return kColormapStops[5];
}

} // namespace aviation::terrain
