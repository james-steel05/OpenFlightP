// SdfAtlas5x7.cpp — loader for the pre-baked 256x256 SDF atlas.
//
// See SdfAtlas5x7.hpp for the class contract. The host-build path
// (AVIATION_HOST_BUILD) is pure logic: the asset validation runs
// without GL, the texture handle stays 0, and the CPU-side bytes
// are still kept so the host test can verify the data path.

#include "geo/SdfAtlas5x7.hpp"

#include <cstring>
#include <utility>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {

// Internal-only copy of the glyph-to-index mapping. We can't
// include ObstacleLabelAtlas.cpp (it would pull in <GLES3/gl3.h>
// via the host's stub) so we duplicate the ~10 lines of logic
// here. If the mapping ever drifts, the host test will catch
// it (uvOffsetForChar('Z') is asserted against a known value).
std::uint8_t glyphIndexLocal(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u >= '0' && u <= '9') return static_cast<std::uint8_t>(u - '0');
    if (u >= 'A' && u <= 'Z') return static_cast<std::uint8_t>(10 + (u - 'A'));
    if (u >= 'a' && u <= 'z') return static_cast<std::uint8_t>(10 + (u - 'a'));
    switch (c) {
        case '_': return 36;
        case '-': return 37;
        case '.': return 38;
        case ' ': return 39;
        case '(': return 40;
        case ')': return 41;
        default:  return 0;
    }
}

} // namespace

SdfAtlas5x7::~SdfAtlas5x7() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    release();
#endif
}

bool SdfAtlas5x7::setData(const std::uint8_t* data, std::size_t size) noexcept {
    if (data == nullptr || size != kBytesExpected) {
        pixels_.clear();
        haveData_ = false;
        return false;
    }
    // Re-arming on identical bytes is a no-op, on different bytes
    // it re-uploads. We compare lengths (cheap) and only memcmp
    // when the sizes match — which they always do here because
    // size == kBytesExpected is a precondition.
    if (pixels_.size() == size && std::memcmp(pixels_.data(), data, size) == 0) {
        return true;
    }
    pixels_.assign(data, data + size);
    haveData_ = true;
    // If a previous upload already happened and the new data is
    // identical, ready_ stays true; if the data changed, we must
    // re-upload, which means ready_ goes false until the GL thread
    // re-runs ensureGlUploaded().
    if (textureId_ != 0u) {
        ready_ = false;
    }
    return true;
}

bool SdfAtlas5x7::ensureGlUploaded() noexcept {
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
        // LINEAR sampling gives sub-pixel distance interpolation:
        // a fragment that lands between two texels gets a
        // bilinear-blended distance, which is what makes the
        // antialiased edge feel continuous. NEAREST would also
        // work but the result is more "stair-steppy" at any
        // screen size that isn't an exact multiple of 16 px per
        // cell.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        // CLAMP_TO_EDGE so a texture sample that goes slightly
        // outside the 256x256 atlas (due to float-precision UV
        // drift) doesn't bleed into a neighbouring cell.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,     GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,     GL_CLAMP_TO_EDGE);
    } else {
        glBindTexture(GL_TEXTURE_2D, textureId_);
    }

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA,
                 static_cast<GLsizei>(kAtlasSizePx),
                 static_cast<GLsizei>(kAtlasSizePx),
                 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixels_.data());

    // We deliberately do NOT clear haveData_ after a successful
    // upload. The ensureGlUploaded() short-circuit on line 80 uses
    // `ready_ && textureId_ != 0u` to return true on subsequent
    // calls without re-uploading, so keeping haveData_=true is
    // safe. We do keep the CPU copy too — a future setData() with
    // DIFFERENT bytes needs to re-upload, which the short-circuit
    // correctly bypasses (setData clears ready_ when the texture
    // already exists, so the next ensureGlUploaded re-uploads).
    // The 64 KB CPU copy is cheap.
    ready_    = true;
    return true;
#endif
}

void SdfAtlas5x7::uvOffsetForChar(char c, float& outU, float& outV) const noexcept {
    const std::uint8_t gi = glyphIndexLocal(c);
    outU = static_cast<float>(gi % 16) / 16.0f;
    outV = static_cast<float>(gi / 16) / 16.0f;
}

void SdfAtlas5x7::release() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (textureId_ != 0u) {
        glDeleteTextures(1, &textureId_);
        textureId_ = 0;
    }
#endif
    // Keep haveData_ / pixels_ intact so the next ensureGlUploaded()
    // after EGL context restore can re-upload the same bytes to the
    // new textureId_. See the matching note in OwnshipIconAtlas::
    // release() — the lifecycle here is identical (GL handle dies,
    // CPU bytes survive, ensureGlUploaded regenerates).
    ready_ = false;
}

} // namespace aviation::geo
