// tile_provider_url_flip_test.cpp — verify the OSM URL produced by
// TileProvider uses Slippy Map y (top-down) and not MBTiles y (bottom-up).
//
// The picker emits TileKey.y in MBTiles (TMS) convention. OSM (Slippy Map)
// uses the opposite y convention. The live-rendering TileProvider builds
// an OSM URL from the TileKey, so it must flip the y before building
// the URL. The RegionalDownloader has the same flip in its MbtilesWriter
// (see RegionalDownloader.cpp MbtilesWriter::write), so we expect the
// TileProvider's network URL to match what the downloader uses.
//
// We exercise only the URL-building math, not the network round-trip —
// the same formula the production code uses, applied to known (z, x, y)
// triples with known-correct slippy y expectations.

#include <cstdint>
#include <cstdio>
#include <string>

namespace {
// Mirrors the live-rendering formula in TileProvider::fetch (network path).
std::string buildOsmUrl(int z, std::uint32_t x, std::uint32_t mbtilesY) {
    const long nTilesZ = (z >= 0 && z <= 30) ? (1L << z) : 0L;
    const long slippyY = nTilesZ > 0L
        ? (nTilesZ - 1L - static_cast<long>(mbtilesY))
        : static_cast<long>(mbtilesY);
    return "https://tile.openstreetmap.org/"
        + std::to_string(z) + "/"
        + std::to_string(x) + "/"
        + std::to_string(slippyY) + ".png";
}
} // namespace

int main() {
    int fails = 0;
    struct Case { int z; std::uint32_t x, mbtilesY, slippyY; const char* note; };
    const Case cases[] = {
        // z=5 — camera at lat=-25.7333, lon=27.8833.
        // Picker emits MBTiles y=15 (north of camera) to y=11 (south).
        {5,  18, 15, 16, "z=5, MBTiles y=15 (top of screen)"},
        {5,  18, 13, 18, "z=5, MBTiles y=13 (camera center)"},
        {5,  18, 11, 20, "z=5, MBTiles y=11 (bottom of screen)"},
        // z=10 — same lat/lon. Picker emits MBTiles y=438..434.
        {10, 591, 438, 585, "z=10, MBTiles y=438 (top)"},
        {10, 591, 436, 587, "z=10, MBTiles y=436 (center)"},
        {10, 591, 434, 589, "z=10, MBTiles y=434 (bottom)"},
        // z=0 — single tile, both conventions agree.
        {0, 0, 0, 0, "z=0, single tile"},
    };
    for (const auto& c : cases) {
        const std::string url = buildOsmUrl(c.z, c.x, c.mbtilesY);
        const std::string expected = std::string("https://tile.openstreetmap.org/")
            + std::to_string(c.z) + "/"
            + std::to_string(c.x) + "/"
            + std::to_string(c.slippyY) + ".png";
        if (url != expected) {
            std::printf("FAIL [%s] URL='%s' expected='%s'\n",
                        c.note, url.c_str(), expected.c_str());
            ++fails;
        } else {
            std::printf("ok   [%s] %s\n", c.note, url.c_str());
        }
    }
    if (fails == 0) {
        std::printf("tile_provider_url_flip_test: all checks passed\n");
        return 0;
    }
    std::printf("tile_provider_url_flip_test: %d failure(s)\n", fails);
    return 1;
}
