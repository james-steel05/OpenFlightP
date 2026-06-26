// obstacle_label_atlas_test.cpp — pure-logic test for ObstacleLabelAtlas.
//
// Exercises only the host-buildable half: constants + glyphIndex().
// The GL upload (init() + drawText) is NDK-only and tested on-device.

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "geo/ObstacleLabelAtlas.hpp"

using aviation::geo::ObstacleLabelAtlas;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

void checkChar(char c, std::uint8_t expected, const char* msg) {
    const auto got = ObstacleLabelAtlas::glyphIndex(c);
    if (got != expected) {
        std::fprintf(stderr, "FAIL: %s: glyphIndex('%c' = 0x%02x) expected %u got %u\n",
                    msg, c, static_cast<unsigned char>(c),
                    static_cast<unsigned>(expected), static_cast<unsigned>(got));
        ++g_failures;
    }
}
} // namespace

int main() {
    // (1) Constants.
    CHECK(ObstacleLabelAtlas::kNumGlyphs == 40, "40 glyphs (0-9 + A-Z + 4 separators)");
    CHECK(ObstacleLabelAtlas::kGlyphSizePx == 16, "16x16 glyph cells");
    CHECK(ObstacleLabelAtlas::kAtlasSizePx == 256, "256x256 atlas texture");
    CHECK(ObstacleLabelAtlas::kMaxLabelChars == 24, "24-char max label length");

    // (2) Digits 0-9 -> glyphs 0..9.
    for (int d = 0; d <= 9; ++d) {
        checkChar(static_cast<char>('0' + d), static_cast<std::uint8_t>(d),
                  "digit -> glyph");
    }

    // (3) A-Z -> glyphs 10..35.
    for (int i = 0; i < 26; ++i) {
        checkChar(static_cast<char>('A' + i), static_cast<std::uint8_t>(10 + i),
                  "uppercase letter -> glyph");
    }

    // (4) Separators -> glyphs 36..39.
    checkChar('_', 36, "underscore");
    checkChar('-', 37, "dash");
    checkChar('.', 38, "dot");
    checkChar(' ', 39, "space");

    // (5) Case-insensitive (lowercase maps to same glyph as uppercase).
    checkChar('a', 10, "lowercase a -> glyph 10 (same as A)");
    checkChar('z', 35, "lowercase z -> glyph 35 (same as Z)");

    // (6) Unknown / empty / non-printable -> glyph 0 (placeholder dot).
    checkChar('\0',  0, "null byte -> placeholder");
    checkChar('!',   0, "exclamation -> placeholder");
    checkChar('@',   0, "at-sign -> placeholder");
    checkChar('[',   0, "bracket -> placeholder");
    checkChar('?',   0, "question mark -> placeholder");

    // (7) isReady() is false before init() (host path).
    aviation::geo::ObstacleLabelAtlas atlas;
    CHECK(!atlas.isReady(), "atlas not ready before init()");

    // (8) init() is a no-op on host (returns false; isReady() stays false).
    CHECK(!atlas.init(), "init() is no-op on host");
    CHECK(!atlas.isReady(), "atlas still not ready after host no-op init()");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "obstacle_label_atlas_test: all checks passed\n");
    return 0;
}