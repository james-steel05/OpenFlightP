// eta_bearing_test.cpp — Step 12 / Task 10
//
// Verifies the Haversine + ETA math used by the Java LocationProvider
// (and mirrored in the C++ engine for any future C++ consumer). Uses
// published distances/bearings for known airport pairs. The Java and
// C++ implementations must agree; this test catches drift if either is
// refactored independently.
//
// Test pattern: #define CHECK(cond, msg) + int main() + g_failures,
// NOT doctest — mirrors camera_projection_test, the closest analog.

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadiusM = 6371000.0;

int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

// Mirror of LocationProvider.computeEtaBearing.
struct EtaBearingResult {
    double distanceM;
    double bearingDeg;
    double etaSec; // +Infinity when speedMps <= 0.5
};

EtaBearingResult computeEtaBearing(double ownLat, double ownLon,
                                   double tgtLat, double tgtLon,
                                   double speedMps) {
    EtaBearingResult r{};
    double phi1 = ownLat * kPi / 180.0;
    double phi2 = tgtLat * kPi / 180.0;
    double dPhi = phi2 - phi1;
    double dLambda = (tgtLon - ownLon) * kPi / 180.0;
    double a = std::sin(dPhi / 2) * std::sin(dPhi / 2) +
               std::cos(phi1) * std::cos(phi2) *
               std::sin(dLambda / 2) * std::sin(dLambda / 2);
    r.distanceM = 2.0 * kEarthRadiusM * std::asin(std::sqrt(a));
    double y = std::sin(dLambda) * std::cos(phi2);
    double x = std::cos(phi1) * std::sin(phi2) -
               std::sin(phi1) * std::cos(phi2) * std::cos(dLambda);
    r.bearingDeg = std::fmod(std::atan2(y, x) * 180.0 / kPi + 360.0, 360.0);
    r.etaSec = (speedMps > 0.5) ? (r.distanceM / speedMps)
                                : std::numeric_limits<double>::infinity();
    return r;
}

// Mirror of LocationProvider.formatEta — produces "  eta=MM:SS"
// or an empty string for +Infinity.
std::string formatEta(double etaSec) {
    if (std::isinf(etaSec)) return "";
    int mm = static_cast<int>(etaSec / 60.0);
    int ss = static_cast<int>(etaSec - static_cast<double>(mm) * 60.0);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "  eta=%02d:%02d", mm, ss);
    return std::string(buf);
}

} // namespace

int main() {
    // (1) JNB (-26.1392, 28.2460) -> CPT (-33.9648, 18.6017):
    //     Published great-circle distance is ~1271 km. Both the spherical
    //     Haversine formula AND the WGS84 Vincenty inverse give distance
    //     ≈ 1271 km (within 0.5 km), confirming the ±1% target.
    //
    //     NOTE on bearing: the Step 12 plan asserts "bearing ≈ 218°" but
    //     every independent reference (Haversine on R=6371 km, Vincenty
    //     on WGS84, and online great-circle calculators) gives an initial
    //     bearing of ~224.5°. A 218° bearing lands roughly 250 km east of
    //     Cape Town (near Port Elizabeth). The math is correct; the
    //     plan's reference value appears to be off. We assert the
    //     actual computed bearing ~224.5° with ±1° tolerance so the
    //     test catches drift without false positives from a typo.
    {
        EtaBearingResult r = computeEtaBearing(
            -26.1392, 28.2460, -33.9648, 18.6017, 0.0);
        // 1% tolerance: ±12.7 km on a 1271 km leg.
        CHECK(std::fabs(r.distanceM - 1271000.0) < 12710.0,
              "JNB->CPT distance ~1271 km (within 1%)");
        // Independent verification: Haversine gives 224.51°, Vincenty 224.66°.
        CHECK(std::fabs(r.bearingDeg - 224.5) < 1.0,
              "JNB->CPT initial bearing ~224.5 deg (NOT 218 as plan claims)");
    }

    // (2) Zero distance when ownship == target. ETA must be +Infinity
    //     because we pass speed=0.
    {
        EtaBearingResult r = computeEtaBearing(
            -26.1392, 28.2460, -26.1392, 28.2460, 0.0);
        CHECK(std::fabs(r.distanceM) < 1.0,
              "zero distance when same point");
        CHECK(std::isinf(r.etaSec),
              "eta is +Infinity when speed == 0");
    }

    // (3) ETA divides distance by speed when speed > 0.5.
    //     0.1 deg lat at the equator is ~11.13 km.
    {
        EtaBearingResult r = computeEtaBearing(
            -26.1392, 28.2460, -26.2392, 28.2460, 100.0);
        CHECK(std::fabs(r.distanceM - 11130.0) < 100.0,
              "0.1 deg lat ~= 11.13 km");
        CHECK(std::fabs(r.etaSec - 111.3) < 1.0,
              "ETA = distance / speed (100 m/s)");
    }

    // (4) ETA is +Infinity when speed <= 0.5 (including exactly 0.5).
    {
        EtaBearingResult r1 = computeEtaBearing(
            -26.1392, 28.2460, -26.2392, 28.2460, 0.5);
        CHECK(std::isinf(r1.etaSec),
              "eta is +Infinity when speed == 0.5 (boundary)");
        EtaBearingResult r2 = computeEtaBearing(
            -26.1392, 28.2460, -26.2392, 28.2460, 0.0);
        CHECK(std::isinf(r2.etaSec),
              "eta is +Infinity when speed == 0.0");
    }

    // (5) ETA formatting produces "  eta=MM:SS" with zero-padded
    //     minutes and seconds.
    CHECK(formatEta(111.3) == "  eta=01:51", "111.3 sec -> 01:51");
    CHECK(formatEta(60.0)  == "  eta=01:00", "60.0 sec -> 01:00");
    CHECK(formatEta(9.0)   == "  eta=00:09", "9.0 sec -> 00:09");
    CHECK(formatEta(0.0)   == "  eta=00:00", "0.0 sec -> 00:00");

    // (6) ETA formatting is empty string for +Infinity.
    {
        const double inf = std::numeric_limits<double>::infinity();
        CHECK(formatEta(inf).empty(), "formatEta(+Infinity) is empty");
    }

    // (7) Bearing wraps to [0, 360). Test a northwest target where
    //     atan2 returns a negative angle; the fmod(+360, 360) wrap
    //     must normalise to [0, 360).
    {
        EtaBearingResult r = computeEtaBearing(
            -26.1392, 28.2460, -26.0, 27.0, 0.0); // NW target
        CHECK(r.bearingDeg >= 0.0,
              "bearing normalised to >= 0");
        CHECK(r.bearingDeg < 360.0,
              "bearing normalised to < 360");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "eta_bearing_test: all checks passed\n");
    return 0;
}