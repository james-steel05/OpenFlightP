// WebMercator.cpp — implementation (M2 / Step 5)
//
// Satisfies: H-FR-01

#include "geometry/WebMercator.hpp"

#include <algorithm>
#include <cmath>

namespace aviation::geometry {

namespace {

constexpr double kPi = 3.14159265358979323846;

// 2^z, capped at a safe ceiling so degenerate zoom values can't blow
// the address space. Zoom 30 already covers the whole planet 1 billion
// times over; we never approach that in practice.
std::uint32_t pow2Clamped(int z) noexcept {
    if (z <= 0) return 1;
    if (z >= 30) return 1u << 30;
    return static_cast<std::uint32_t>(1) << z;
}

} // namespace

std::uint32_t Mercator::axisExtent(int z) noexcept {
    return pow2Clamped(z);
}

std::pair<std::uint32_t, std::uint32_t>
Mercator::deg2num(double latDeg, double lonDeg, int z) noexcept {
    if (z < 0) z = 0;
    if (z > 30) z = 30;
    const std::uint32_t n = pow2Clamped(z);

    // Clamp latitude to the Web Mercator valid range to avoid NaN.
    // Mercator asymptotes at +/- 85.05113° (the Web Mercator limit).
    if (latDeg >  85.05113) latDeg =  85.05113;
    if (latDeg < -85.05113) latDeg = -85.05113;

    const double latRad = latDeg * kPi / 180.0;

    // X: simple linear mapping of longitude to [0, n].
    const double xt = ((lonDeg + 180.0) / 360.0) * static_cast<double>(n);

    // Y: standard Slippy Map formula. Equivalent to (1 - asinh(tan(lat)) / π) / 2 * n
    // via the half-angle identity asinh(tan(x)) = log(tan(π/4 + x/2)).
    // The y axis is flipped (y=0 at the top / north) so the formula
    // returns the index in [0, n-1] counting from the top.
    const double yt_raw = (1.0 - std::log(
            std::tan(kPi / 4.0 + latRad / 2.0)
        ) / kPi) / 2.0 * static_cast<double>(n);
    // Numerical safety: if cos(lat) is very small (near +/- 90°), the
    // formula can blow up. Clamp before casting.
    double yt = yt_raw;
    if (!(yt >= 0.0)) yt = 0.0;

    auto clamp = [n](double v) -> std::uint32_t {
        if (v < 0.0) return 0;
        if (v >= static_cast<double>(n)) return n - 1;
        return static_cast<std::uint32_t>(v);
    };
    return {clamp(xt), clamp(yt)};
}

std::pair<double, double>
Mercator::num2deg(std::uint32_t x, std::uint32_t y, int z) noexcept {
    if (z < 0) z = 0;
    if (z > 30) z = 30;
    const std::uint32_t n = pow2Clamped(z);
    if (x >= n) x = n - 1;
    if (y >= n) y = n - 1;

    const double lonDeg = static_cast<double>(x) / static_cast<double>(n) * 360.0 - 180.0;
    // Inverse of the Y formula in deg2num:
    //   y_raw = (1 - log(tan(π/4 + lat/2) / cos(lat)) / π) / 2 * n
    // Let Y = y_raw / n * 2 = 1 - log(tan(π/4 + lat/2) / cos(lat)) / π
    //      log(tan(π/4 + lat/2) / cos(lat)) / π = 1 - Y
    //      tan(π/4 + lat/2) / cos(lat) = exp(π * (1 - Y))
    // Equivalently: lat = atan(sinh(π * (1 - 2y/n)))
    const double yRatio = static_cast<double>(y) / static_cast<double>(n);
    const double latRad = std::atan(std::sinh(kPi * (1.0 - 2.0 * yRatio)));
    const double latDeg = latRad * 180.0 / kPi;
    return {latDeg, lonDeg};
}

} // namespace aviation::geometry