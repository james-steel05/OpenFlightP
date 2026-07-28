// ObstacleLabelAtlas.cpp — pre-baked 16x16 ASCII glyph atlas (Step 10)
//                        real 5x7 bitmap rasterizer (Step 10 follow-up)

#include "geo/ObstacleLabelAtlas.hpp"
#include "geo/Glyph5x7.hpp"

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

    // Step 10 follow-up: bake a real 5x7 ASCII font into the atlas via
    // Glyph5x7::rasterizeAll. The placeholder boxes (outlined 16x16
    // cells) were disabled here because users saw them as "strings of
    // black boxes" at high zoom. The 5x7 rasterizer is a header-only
    // constexpr helper — no vendored deps, no font subsetting.
    std::uint8_t pixels[ObstacleLabelAtlas::kAtlasSizePx *
                        ObstacleLabelAtlas::kAtlasSizePx * 4];
    rasterizeAll(pixels);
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

bool ObstacleLabelAtlas::initOutlined() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Idempotent: same handle, different content. If we already
    // baked the outlined variant, nothing to do.
    if (ready_) return true;
    if (textureId_ != 0u) {
        // An init() may have run first (white-on-transparent) — we
        // need to re-bake the texture with the outline. Delete the
        // old handle and re-upload.
        glDeleteTextures(1, &textureId_);
        textureId_ = 0;
    }
    glGenTextures(1, &textureId_);
    if (textureId_ == 0u) return false;
    glBindTexture(GL_TEXTURE_2D, textureId_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,     GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,     GL_CLAMP_TO_EDGE);

    (void)programId_;
    (void)colorLoc_;
    (void)samplerLoc_;

    // Bake the 5x7 font with a 1-px black outline. White interior
    // sits on top of the black ring so the glyph silhouette matches
    // the original (non-dilated) shape. See Glyph5x7::rasterizeAllOutlined
    // for the two-pass algorithm.
    std::uint8_t pixels[ObstacleLabelAtlas::kAtlasSizePx *
                        ObstacleLabelAtlas::kAtlasSizePx * 4];
    rasterizeAllOutlined(pixels,
                         Rgba8{255, 255, 255, 255},  // foreground
                         Rgba8{0,   0,   0,   255}); // outline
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