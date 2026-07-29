// aerodrome_nearest_test.cpp — host test for the tap-to-inspect math
//                              (Phase 2)
//
// Mirrors Engine::nearestAerodrome without the Engine class itself:
// the C++ side does screenToLatLon under cameraMutex_ (covered by the
// existing camera_projection_test), then walks the Quadtree in a
// small lat/lon bbox around the tap, then re-projects each candidate
// back to screen pixels via worldToScreen and picks the one with the
// smallest squared pixel distance. This test exercises the same three
// pieces in isolation against a real AerodromeStore, and confirms
// the threshold (bestDist2 > 40*40 == miss) works correctly.
//
// Pure host build: no GL, no Engine. Camera is a real aviation::geo::Camera
// with a known viewport, so the test exercises the production math end
// to end.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "geo/AerodromeStore.hpp"
#include "geo/Camera.hpp"
#include "geometry/Quadtree.hpp"
#include "parser/AerodromeParser.hpp"

using aviation::geo::AerodromeStore;
using aviation::geo::Camera;
using aviation::geometry::Bounds;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

#define CHECK_NEAR(a, b, eps, msg) \
    do { auto _a = (a); auto _b = (b); auto _e = (eps); \
         if (!(std::fabs(_a - _b) <= _e)) { \
            std::fprintf(stderr, "FAIL: %s: %.6f != %.6f (line %d)\n", \
                        msg, _a, _b, __LINE__); \
            ++g_failures; \
    } } while (0)

// A miniature of Engine::nearestAerodrome's screen-space pick, so the
// test can be run without the Engine. The Engine version additionally
// takes the cameraMutex_ and computes the degree-radius using the
// camera's pxPerSlippyUnit (which is what the lock protects). This
// function re-uses the same Camera API so the math is identical.
//
// Returns true on hit, populating outIcao, outLat, outLon.
bool pickNearest(const AerodromeStore& store,
                 const Camera& cam,
                 double sx, double sy,
                 double tapRadiusPx,
                 std::uint32_t& outId,
                 char* outIcao, std::size_t icaoCap,
                 double& outLat, double& outLon) {
    // (1) Tap -> lat/lon.
    double tapLat = 0.0, tapLon = 0.0;
    cam.screenToLatLon(sx, sy, tapLat, tapLon);

    // (2) Convert the screen-radius (in px) to a degree-radius in
    //     lat AND in lon. The Y path needs cos(lat) for Mercator
    //     compression; the X path does not. The math mirrors
    //     Camera::worldToScreen: 1 world unit (at floor zoom z) = 360/2^z
    //     deg, and 1 px = 4 / (2^z * viewport) world units. So
    //     degPerPxX = (4 / (2^z * width)) * 360.
    if (cam.width == 0 || cam.height == 0) return false;
    const int z = static_cast<int>(std::floor(cam.zoom));
    if (z < 0) return false;
    const double scale = static_cast<double>(1ULL << z);
    const double degPerPxX = (4.0 * 360.0) / (scale * static_cast<double>(cam.width));
    const double degPerPxY = (4.0 * 360.0) / (scale * static_cast<double>(cam.height))
                           * std::cos(tapLat * 3.14159265358979323846 / 180.0);
    double radiusDegLat = std::fabs(tapRadiusPx * degPerPxY);
    double radiusDegLon = std::fabs(tapRadiusPx * degPerPxX);
    // Clamp (matches the Engine's safety net).
    if (radiusDegLat > 5.0) radiusDegLat = 5.0;
    if (radiusDegLon > 5.0) radiusDegLon = 5.0;

    // (3) Walk the Quadtree for the bbox around the tap. Bounded to
    //     16 candidates — the screen-space filter below is the real
    //     selector, so 16 is plenty.
    const Bounds<double> tapBbox{
        tapLat - radiusDegLat, tapLat + radiusDegLat,
        tapLon - radiusDegLon, tapLon + radiusDegLon
    };
    std::vector<std::uint32_t> cands;
    store.nearestInRadius(tapBbox, cands, 16);
    if (cands.empty()) return false;

    // (4) Re-project each candidate to screen pixels; pick the closest
    //     by squared distance, with a tapRadiusPx reject threshold.
    const double r2 = tapRadiusPx * tapRadiusPx;
    double bestDist2 = r2 + 1.0;  // anything > r2 is a miss
    std::uint32_t bestId = 0;
    for (std::uint32_t id : cands) {
        const auto& rec = store.record(id);
        double cx = 0.0, cy = 0.0;
        cam.worldToScreen(rec.latDD, rec.lonDD, cx, cy);
        const double dx = cx - sx;
        const double dy = cy - sy;
        const double d2 = dx * dx + dy * dy;
        if (d2 < bestDist2) {
            bestDist2 = d2;
            bestId = id;
        }
    }
    if (bestDist2 > r2) return false;
    const auto& best = store.record(bestId);
    outLat = best.latDD;
    outLon = best.lonDD;
    if (outIcao != nullptr && icaoCap > 0) {
        std::snprintf(outIcao, icaoCap, "%s", best.icao);
    }
    outId = bestId;
    return true;
}

} // namespace

int main() {
    // Synthetic dataset: three airports clustered around the camera
    // centre, all within a fraction of a pixel of each other in screen
    // space. The middle one (FAOR) is at the exact camera centre, the
    // other two (FAL1, FAL2) are 0.0005 deg (≈ 50 m at this lat) west
    // and east respectively. The exact px-projection depends on
    // viewport, but at z=12 / 1080 wide the spacing is < 1 px so all
    // three land at essentially the centre of the screen.
    AerodromeStore store;
    {
        const std::string csv =
            "ICAO,Name,Type,LatDD,LonDD,ElevFt\n"
            "FAL1,ALPHA,AD,-26.1,28.0995,1000\n"
            "FAOR,BETA,AD,-26.1,28.1000,2000\n"
            "FAL2,GAMMA,AD,-26.1,28.1005,3000\n";
        store.loadFromText(csv);
    }
    CHECK(store.size() == std::size_t(3), "loaded 3 records");

    // Camera centred on FAOR (lat=-26.1, lon=28.1) at zoom 12, on a
    // 1080x1920 viewport. worldToScreen projects the camera centre
    // to (540, 960) — the screen centre.
    Camera cam{};
    cam.lat  = -26.1;
    cam.lon  =  28.1;
    cam.zoom = 12.0;
    cam.width  = 1080;
    cam.height = 1920;

    // Sanity-check: the camera centre projects to the viewport centre.
    {
        double sx = 0.0, sy = 0.0;
        cam.worldToScreen(-26.1, 28.1, sx, sy);
        CHECK_NEAR(sx, 540.0, 1e-3, "camera centre -> screen centre X");
        CHECK_NEAR(sy, 960.0, 1e-3, "camera centre -> screen centre Y");
    }

    // (1) Tap at the exact centre — should hit one of the three. The
    //     pick is "first seen wins" since all 3 are within sub-pixel
    //     distance, but FAOR is the exact centre and the iteration
    //     order from Quadtree::query is implementation-defined. We
    //     just assert a hit; the by-id ordering test is below.
    {
        const double sx = 540.0;
        const double sy = 960.0;
        std::uint32_t id = 0;
        char icao[8] = {};
        double lat = 0.0, lon = 0.0;
        const bool hit = pickNearest(store, cam, sx, sy, 40.0,
                                     id, icao, sizeof(icao), lat, lon);
        CHECK(hit, "centre tap hits something");
        // Verify it's one of the three by checking the lat/lon are
        // within the cluster.
        CHECK_NEAR(lat, -26.1, 1e-3, "centre tap lat near camera lat");
        CHECK(lon > 28.099 && lon < 28.101,
              "centre tap lon near camera lon");
    }

    // (2) Tap 30 px east of centre. FAL2 (0.0005 deg east of cam
    //     centre) projects to roughly 6 px east of screen centre at
    //     z=12 / 1080; the same for FAL1 (~6 px west). The 40 px
    //     radius still catches all 3, but FAL2 is the closest, then
    //     FAOR, then FAL1. Iterate-and-keep-best is order-
    //     independent: the result is whichever candidate is closest,
    //     not the first one parsed.
    //
    //     At z=12 / w=1080, degPerPxX = 4*360 / (4096*1080) = 3.255e-4
    //     deg/px. 0.0005 deg = 0.0005/3.255e-4 = 1.54 px.
    //     So FAL2 lands ~1.54 px east of centre, ~28.5 px east of the
    //     (centre + 30 east) tap. FAL1 lands ~31.5 px west. FAOR is
    //     ~30 px west. All 3 are within the 40 px radius; FAL2 is the
    //     closest.
    {
        const double sx = 540.0 + 30.0;
        const double sy = 960.0;
        std::uint32_t id = 0;
        char icao[8] = {};
        double lat = 0.0, lon = 0.0;
        const bool hit = pickNearest(store, cam, sx, sy, 40.0,
                                     id, icao, sizeof(icao), lat, lon);
        CHECK(hit, "30 px east tap hits something");
        // FAL2 is at 28.1005, FAOR at 28.1, FAL1 at 28.0995. With a
        // 30 px east tap, FAL2 is ~28.5 px away, FAOR is ~30 px
        // away, FAL1 is ~31.5 px away. The pick is the closest one
        // which is FAL2.
        CHECK(std::string(icao) == "FAL2",
              "30 px east tap returns FAL2 (closest to the tap)");
    }

    // (3) Tap 30 px west of centre — symmetric, expects FAL1.
    {
        const double sx = 540.0 - 30.0;
        const double sy = 960.0;
        std::uint32_t id = 0;
        char icao[8] = {};
        double lat = 0.0, lon = 0.0;
        const bool hit = pickNearest(store, cam, sx, sy, 40.0,
                                     id, icao, sizeof(icao), lat, lon);
        CHECK(hit, "30 px west tap hits something");
        CHECK(std::string(icao) == "FAL1",
              "30 px west tap returns FAL1");
    }

    // (4) Tap on the exact centre with 5 px radius — FAL2/FAL1 are
    //     ~1.5 px away, FAOR is 0 px. All 3 inside 5 px; closest is
    //     FAOR.
    {
        const double sx = 540.0;
        const double sy = 960.0;
        std::uint32_t id = 0;
        char icao[8] = {};
        double lat = 0.0, lon = 0.0;
        const bool hit = pickNearest(store, cam, sx, sy, 5.0,
                                     id, icao, sizeof(icao), lat, lon);
        CHECK(hit, "5 px-radius centre tap hits something");
        CHECK(std::string(icao) == "FAOR",
              "5 px-radius centre tap returns FAOR (the exact centre)");
    }

    // (5) Tap on empty space — 500 px east of centre. No facility is
    //     within 40 px; should miss even though the Quadtree bbox
    //     (40 px -> ~0.013 deg radius) might catch some.
    {
        const double sx = 540.0 + 500.0;
        const double sy = 960.0;
        std::uint32_t id = 0;
        char icao[8] = {};
        double lat = 0.0, lon = 0.0;
        const bool hit = pickNearest(store, cam, sx, sy, 40.0,
                                     id, icao, sizeof(icao), lat, lon);
        CHECK(!hit, "500 px east tap misses (no facility in 40 px radius)");
    }

    // (6) Tap on the very top edge of the viewport — no facilities
    //     projected up there. Should miss.
    {
        const double sx = 540.0;
        const double sy = 10.0;  // 10 px from the top
        std::uint32_t id = 0;
        char icao[8] = {};
        double lat = 0.0, lon = 0.0;
        const bool hit = pickNearest(store, cam, sx, sy, 40.0,
                                     id, icao, sizeof(icao), lat, lon);
        CHECK(!hit, "10-px-from-top tap misses");
    }

    // (7) Empty store — any tap should miss.
    {
        AerodromeStore empty;
        std::uint32_t id = 0;
        char icao[8] = {};
        double lat = 0.0, lon = 0.0;
        const bool hit = pickNearest(empty, cam, 540.0, 960.0, 40.0,
                                     id, icao, sizeof(icao), lat, lon);
        CHECK(!hit, "tap on empty store misses");
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "aerodrome_nearest_test: all checks passed\n");
    return 0;
}
