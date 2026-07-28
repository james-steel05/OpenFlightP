// OwnshipIconAtlas.cpp — RGBA8 ownship icon texture loader.
//
// Mirror of SdfAtlas5x7.cpp. The texture is dimension-agnostic; the
// only constant is the defensive kMaxDimension cap.
//
// GL body is gated by AVIATION_HOST_BUILD. On host, ensureGlUploaded
// is a no-op returning false; tests exercise the data path.

#include "geo/OwnshipIconAtlas.hpp"

#include <cstring>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

OwnshipIconAtlas::~OwnshipIconAtlas() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    release();
#endif
}

bool OwnshipIconAtlas::setData(const std::uint8_t* rgba,
                               std::uint32_t width,
                               std::uint32_t height) noexcept {
    if (rgba == nullptr || width == 0u || height == 0u ||
        width > kMaxDimension || height > kMaxDimension) {
        pixels_.clear();
        haveData_ = false;
        width_    = 0;
        height_   = 0;
        return false;
    }

    const std::size_t byteCount =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;

    // Idempotency check: same dimensions and identical bytes is a
    // no-op (don't churn the upload state).
    if (haveData_ && width_ == width && height_ == height &&
        pixels_.size() == byteCount &&
        std::memcmp(pixels_.data(), rgba, byteCount) == 0) {
        return true;
    }

    pixels_.assign(rgba, rgba + byteCount);
    width_    = width;
    height_   = height;
    haveData_ = true;
    // Re-arm: if a previous upload already happened and the data
    // changed, ready_ goes false so the GL thread re-uploads on
    // its next ensureGlUploaded().
    if (textureId_ != 0u) {
        ready_ = false;
    }
    return true;
}

bool OwnshipIconAtlas::ensureGlUploaded() noexcept {
#if defined(AVIATION_HOST_BUILD)
    (void)pixels_;
    (void)haveData_;
    return false;
#else
    if (!haveData_ || pixels_.empty()) return false;
    if (ready_ && textureId_ != 0u)   return true;

    if (textureId_ == 0u) {
        glGenTextures(1, &textureId_);
        if (textureId_ == 0u) return false;
        glBindTexture(GL_TEXTURE_2D, textureId_);
        // LINEAR sampling for sub-pixel distance interpolation
        // (the icon is at most 48 px on screen, so the bilinear
        // filter noticeably smooths the silhouette edge).
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        // CLAMP_TO_EDGE so a texture sample that goes slightly
        // outside [0,1] (due to float-precision UV drift) doesn't
        // bleed into the opposite edge of the icon.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,     GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,     GL_CLAMP_TO_EDGE);
    } else {
        glBindTexture(GL_TEXTURE_2D, textureId_);
    }

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA,
                 static_cast<GLsizei>(width_),
                 static_cast<GLsizei>(height_),
                 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixels_.data());

    // Same "keep CPU copy after upload" rationale as SdfAtlas5x7:
    // a future setData() with DIFFERENT bytes must trigger a
    // re-upload, which the short-circuit at the top of this
    // function correctly bypasses (setData clears ready_ when
    // the texture already exists, so the next ensureGlUploaded
    // re-uploads). The 64 KB-ish CPU copy is cheap.
    ready_ = true;
    return true;
#endif
}

void OwnshipIconAtlas::release() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (textureId_ != 0u) {
        glDeleteTextures(1, &textureId_);
        textureId_ = 0;
    }
#endif
    // We deliberately keep haveData_ / pixels_ / width_ / height_
    // intact across release(). The EGL context that owns textureId_
    // is about to die, but the CPU-side bytes are still valid — so
    // after the new EGL context comes up, the next ensureGlUploaded()
    // will regenerate textureId_ + glTexImage2D from the same bytes
    // and the icon reappears. Clearing pixels_ here would force the
    // JNI layer to re-push the PNG every resume cycle (slow, and the
    // user would see the chevron disappear until the network/PNG
    // decode round-trip completes). The pattern matches the
    // shutdownGl->reinitGl lifecycle for renderer handles: zero the
    // GL-side handle, leave the CPU-side data.
    ready_ = false;
}

} // namespace aviation::geo
