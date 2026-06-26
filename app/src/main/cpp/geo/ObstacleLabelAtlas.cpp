// ObstacleLabelAtlas.cpp — pre-baked 16x16 ASCII glyph atlas (Step 10)

#include "geo/ObstacleLabelAtlas.hpp"

#include <cctype>
#include <cstring>

namespace aviation::geo {

std::uint8_t ObstacleLabelAtlas::glyphIndex(char c) noexcept {
    // Order matches spec §"Color mapping" — index 0 is the placeholder
    // dot (drawn for any unknown / non-printable input).
    unsigned char u = static_cast<unsigned char>(c);
    if (u >= '0' && u <= '9') return static_cast<std::uint8_t>(u - '0');
    if (u >= 'A' && u <= 'Z') return static_cast<std::uint8_t>(10 + (u - 'A'));
    if (u >= 'a' && u <= 'z') return static_cast<std::uint8_t>(10 + (u - 'a'));
    switch (c) {
        case '_': return 36;
        case '-': return 37;
        case '.': return 38;
        case ' ': return 39;
        default:  return 0;
    }
}

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

#if !defined(AVIATION_HOST_BUILD)
namespace {

// Build a tiny placeholder 256x256 RGBA atlas: glyph cells are filled
// white-on-transparent. The full BDF-style rasterizer is deferred —
// the immediate goal is to exercise the per-frame label draw path
// end-to-end (per-vertex UV offset + sampler). A follow-up task can
// replace this stub bitmap with a real rasterizer.
void buildPlaceholderAtlas(std::uint8_t* out256x256x4) noexcept {
    // Start fully transparent.
    std::memset(out256x256x4, 0,
                ObstacleLabelAtlas::kAtlasSizePx *
                ObstacleLabelAtlas::kAtlasSizePx * 4);
    // Fill each glyph cell with a faint white outline so the user
    // sees SOMETHING on screen. 16 px cells, 256 / 16 = 16 cells
    // per axis.
    for (std::uint32_t cy = 0; cy < 16; ++cy) {
        for (std::uint32_t cx = 0; cx < 16; ++cx) {
            const std::uint32_t x0 = cx * ObstacleLabelAtlas::kGlyphSizePx;
            const std::uint32_t y0 = cy * ObstacleLabelAtlas::kGlyphSizePx;
            // Outline (1-px border) so each cell is visible.
            for (std::uint32_t py = 0;
                 py < ObstacleLabelAtlas::kGlyphSizePx; ++py) {
                for (std::uint32_t px = 0;
                     px < ObstacleLabelAtlas::kGlyphSizePx; ++px) {
                    const bool edge =
                        (px == 0 || px == ObstacleLabelAtlas::kGlyphSizePx - 1 ||
                         py == 0 || py == ObstacleLabelAtlas::kGlyphSizePx - 1);
                    if (!edge) continue;
                    const std::uint32_t idx =
                        4 * ((y0 + py) * ObstacleLabelAtlas::kAtlasSizePx +
                             (x0 + px));
                    out256x256x4[idx + 0] = 255;
                    out256x256x4[idx + 1] = 255;
                    out256x256x4[idx + 2] = 255;
                    out256x256x4[idx + 3] = 255;
                }
            }
        }
    }
}

} // namespace
#endif

bool ObstacleLabelAtlas::init() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Idempotent: if we already built the texture, nothing to do.
    if (ready_) return true;
    if (textureId_ != 0u) return true;

    glGenTextures(1, &textureId_);
    if (textureId_ == 0u) return false;
    glBindTexture(GL_TEXTURE_2D, textureId_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,     GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,     GL_CLAMP_TO_EDGE);

    // The programId_ / colorLoc_ / samplerLoc_ fields are reserved for
    // a future in-atlas text draw path (this class does not currently
    // own a program — the renderer does). They are kept in the header
    // to avoid ABI churn when the next task wires a real text shader.
    (void)programId_;
    (void)colorLoc_;
    (void)samplerLoc_;

    std::uint8_t pixels[ObstacleLabelAtlas::kAtlasSizePx *
                        ObstacleLabelAtlas::kAtlasSizePx * 4];
    buildPlaceholderAtlas(pixels);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA,
                 static_cast<GLsizei>(ObstacleLabelAtlas::kAtlasSizePx),
                 static_cast<GLsizei>(ObstacleLabelAtlas::kAtlasSizePx),
                 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);

    ready_ = true;
    return true;
#else
    return false;
#endif
}

std::uint32_t ObstacleLabelAtlas::textureId() const noexcept {
#if !defined(AVIATION_HOST_BUILD)
    return textureId_;
#else
    return 0;
#endif
}

#if !defined(AVIATION_HOST_BUILD)
void ObstacleLabelAtlas::release() noexcept {
    if (textureId_ != 0u) {
        glDeleteTextures(1, &textureId_);
        textureId_ = 0;
    }
    ready_ = false;
}
#endif

ObstacleLabelAtlas::~ObstacleLabelAtlas() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    release();
#endif
}

} // namespace aviation::geo