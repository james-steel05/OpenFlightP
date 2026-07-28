// ownship_icon_atlas_test.cpp — Step 12 (resumed, textured)
//
// Pure-logic tests for OwnshipIconAtlas (the loader class — not the
// renderer). Mirrors the obstacle_label_atlas_test.cpp pattern:
// the GL body is compiled out on host (the test binary is built
// with -D AVIATION_HOST_BUILD=1), so ensureGlUploaded() always
// returns false and isReady() stays false even after setData().
// We exercise the data path: setData validation, width/height
// accessors, and the idempotency contract (same bytes -> no
// re-arm; different bytes -> re-arm).

#include "geo/OwnshipIconAtlas.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

using aviation::geo::OwnshipIconAtlas;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

int main() {
    // (1) Null input is rejected.
    {
        OwnshipIconAtlas a;
        CHECK(!a.setData(nullptr, 1, 1), "null rgba rejected");
        CHECK(!a.hasData(),               "no data after null");
        CHECK(a.width()  == 0,            "width 0 after null");
        CHECK(a.height() == 0,            "height 0 after null");
    }

    // (2) Zero dimension rejected.
    {
        OwnshipIconAtlas a;
        const std::uint8_t px[4] = {0, 0, 0, 0};
        CHECK(!a.setData(px, 0, 1),  "zero width rejected");
        CHECK(!a.setData(px, 1, 0),  "zero height rejected");
        CHECK(!a.setData(px, 0, 0),  "both zero rejected");
    }

    // (3) 1x1 accepted.
    {
        OwnshipIconAtlas a;
        const std::uint8_t px[4] = {255, 0, 0, 255};
        CHECK(a.setData(px, 1, 1),   "1x1 setData OK");
        CHECK(a.hasData(),           "has data after 1x1 setData");
        CHECK(a.width()  == 1,       "width 1");
        CHECK(a.height() == 1,       "height 1");
        // On host, isReady() stays false because ensureGlUploaded
        // is a no-op. The renderer's drawFrame uses isReady() to
        // skip on host builds; that's the contract.
        CHECK(!a.isReady(),          "host: isReady false (no GL upload)");
    }

    // (4) 4x4 accepted.
    {
        OwnshipIconAtlas a;
        std::vector<std::uint8_t> px(4 * 4 * 4, 0xFF);
        CHECK(a.setData(px.data(), 4, 4), "4x4 setData OK");
        CHECK(a.hasData(),                "has data after 4x4 setData");
        CHECK(a.width()  == 4,            "width 4");
        CHECK(a.height() == 4,            "height 4");
    }

    // (5) Dimension above kMaxDimension rejected.
    {
        OwnshipIconAtlas a;
        const std::uint8_t px[4] = {0, 0, 0, 0};
        CHECK(!a.setData(px, OwnshipIconAtlas::kMaxDimension + 1, 1),
              "width above kMaxDimension rejected");
        CHECK(!a.setData(px, 1, OwnshipIconAtlas::kMaxDimension + 1),
              "height above kMaxDimension rejected");
    }

    // (6) Idempotency: same bytes re-armed is a no-op (still
    // returns true and the accessors stay the same).
    {
        OwnshipIconAtlas a;
        const std::uint8_t px[4] = {1, 2, 3, 4};
        CHECK(a.setData(px, 1, 1), "first setData OK");
        CHECK(a.setData(px, 1, 1), "same-bytes setData is a no-op (true)");
        CHECK(a.width()  == 1,     "width still 1");
        CHECK(a.height() == 1,     "height still 1");
    }

    // (7) Re-arm with different bytes succeeds.
    {
        OwnshipIconAtlas a;
        const std::uint8_t px1[4] = {1, 2, 3, 4};
        const std::uint8_t px2[4] = {5, 6, 7, 8};
        CHECK(a.setData(px1, 1, 1), "first setData OK");
        CHECK(a.setData(px2, 1, 1), "different-bytes setData re-arms");
    }

    // (8) Different dimensions re-arms.
    {
        OwnshipIconAtlas a;
        const std::uint8_t px1x1[4] = {0, 0, 0, 0};
        std::vector<std::uint8_t> px4x4(4 * 4 * 4, 0);
        CHECK(a.setData(px1x1, 1, 1),          "first 1x1 setData OK");
        CHECK(a.setData(px4x4.data(), 4, 4),   "different-dim setData re-arms");
        CHECK(a.width()  == 4,                 "width 4 after re-arm");
        CHECK(a.height() == 4,                 "height 4 after re-arm");
    }

    // (9) Release clears GL state, keeps CPU bytes so the next EGL
    //     context can re-upload without re-decoding the PNG. This
    //     matches the shutdownGl()->reinitGl() lifecycle: the GL
    //     handle dies, the CPU bytes survive.
    {
        OwnshipIconAtlas a;
        const std::uint8_t px[4] = {0, 0, 0, 0};
        a.setData(px, 1, 1);
        CHECK(a.hasData(), "has data before release");
        a.release();
        // CPU bytes + dimensions SURVIVE release(); only the GL
        // texture handle and ready_ flag are zeroed.
        CHECK(a.hasData(),         "data preserved across release");
        CHECK(a.width()  == 1,     "width preserved across release");
        CHECK(a.height() == 1,     "height preserved across release");
        CHECK(!a.isReady(),        "not ready after release");
        CHECK(a.textureId() == 0,  "texture handle zeroed");
    }

    // (10) Destructor on a default-constructed atlas is safe (no GL).
    {
        OwnshipIconAtlas a;
        // No setData; destructor must not crash.
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_icon_atlas_test: all checks passed\n");
    return 0;
}
