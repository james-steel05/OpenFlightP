// ownship_icon_real_asset_test.cpp — smoke test that the real
// ownship_icon.png asset decodes + populates the OwnshipIconAtlas
// data path. Catches regressions where the production asset is
// rejected by PngDecoder (encoding, format, alpha channel) or
// by OwnshipIconAtlas::setData (dimension cap, validation).
//
// The GL body is compiled out on host (no EGL context), so the
// texture upload path isn't exercised here — that's the device's
// job. This test verifies the data path: file read -> PNG decode
// -> RGBA8 bytes -> atlas setData -> accessors reflect the right
// width/height/bytes.
//
// argv[1] is the path to the real PNG. Without it, the test exits
// 2 (mirrors obstacle_real_asset_parse_test's contract).

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "geo/OwnshipIconAtlas.hpp"
#include "geo/PngDecoder.hpp"

using aviation::geo::OwnshipIconAtlas;
using aviation::geo::PngDecoder;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <ownship_icon.png>\n", argv[0]);
        return 2;
    }
    std::ifstream f(argv[1], std::ios::binary);
    if (!f) {
        std::fprintf(stderr, "could not open %s\n", argv[1]);
        return 2;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string bytes = ss.str();
    CHECK(!bytes.empty(), "asset bytes non-empty");

    // Sanity: the asset must start with the PNG magic.
    CHECK(bytes.size() >= 8, "asset at least 8 bytes");
    if (bytes.size() >= 4) {
        const bool magicOk = (std::uint8_t(bytes[0]) == 0x89 &&
                              std::uint8_t(bytes[1]) == 0x50 &&
                              std::uint8_t(bytes[2]) == 0x4E &&
                              std::uint8_t(bytes[3]) == 0x47);
        CHECK(magicOk, "PNG magic present");
    }

    // Sniff + decode. decode is a non-static member (it holds
    // libpng setjmp state), so instantiate a local PngDecoder.
    CHECK(PngDecoder::sniff(
              reinterpret_cast<const std::uint8_t*>(bytes.data()),
              bytes.size()) == PngDecoder::Format::PNG,
          "sniff says PNG");

    std::vector<std::uint8_t> rgba;
    std::uint32_t w = 0, h = 0;
    PngDecoder decoder;
    CHECK(decoder.decode(
              reinterpret_cast<const std::uint8_t*>(bytes.data()),
              bytes.size(), rgba, w, h),
          "PNG decode succeeded");
    CHECK(w > 0 && h > 0, "decoded dimensions > 0");
    CHECK(rgba.size() == static_cast<std::size_t>(w) * h * 4u,
          "rgba size matches 4*w*h");

    // The icon's background should be transparent — there must be
    // at least one pixel with alpha=0. (The whole background around
    // the silhouette is alpha=0; the silhouette itself is opaque.)
    bool hasAlphaZero = false;
    for (std::size_t i = 3; i < rgba.size(); i += 4) {
        if (rgba[i] == 0) { hasAlphaZero = true; break; }
    }
    CHECK(hasAlphaZero, "icon has at least one transparent pixel");

    // Hand the decoded RGBA8 to the atlas.
    OwnshipIconAtlas atlas;
    CHECK(atlas.setData(rgba.data(), w, h), "atlas.setData OK");
    CHECK(atlas.hasData(),                  "atlas has data");
    CHECK(atlas.width()  == w,              "atlas width matches decode");
    CHECK(atlas.height() == h,              "atlas height matches decode");

    // Idempotency: same bytes re-armed is a no-op.
    CHECK(atlas.setData(rgba.data(), w, h), "atlas re-arm with same bytes OK");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_icon_real_asset_test: all checks passed "
                         "(%u x %u, %zu RGBA bytes)\n",
                 w, h, rgba.size());
    return 0;
}
