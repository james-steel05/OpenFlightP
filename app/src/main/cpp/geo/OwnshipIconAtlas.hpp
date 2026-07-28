// OwnshipIconAtlas.hpp — pre-decoded RGBA8 ownship icon texture.
//
// Two-phase pattern (mirror of SdfAtlas5x7):
//   * setData(rgba, w, h) is called from the JNI worker thread (no EGL).
//     Validates w/h > 0, copies the RGBA8 bytes into pixels_ (a CPU
//     std::vector), and stores width_/height_. If a texture already
//     exists and the bytes differ, the ready_ flag is cleared so the
//     next ensureGlUploaded() re-uploads.
//   * ensureGlUploaded() runs on the GL thread (called lazily from
//     OwnshipRenderer::drawFrame). Generates the texture, sets
//     LINEAR/CLAMP_TO_EDGE parameters, and uploads the RGBA8 pixels
//     via glTexImage2D. Idempotent: subsequent calls with no
//     setData() change are no-ops.
//
// The atlas is **dimension-agnostic** — there is no fixed kAtlasSizePx.
// Whatever width/height PngDecoder::decode returns is what gets
// uploaded. The renderer's constant 48x48 px on-screen size is
// enforced by the vertex shader, not by the texture dimensions.
//
// Host-build path: the GL body is compiled out behind
// AVIATION_HOST_BUILD so the host build can exercise the data path
// (setData + accessors) without a real EGL context.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace aviation::geo {

class OwnshipIconAtlas {
public:
    // Defensive upper bound on icon size. The asset should be < 30 KB
    // (a few hundred px on a side); anything bigger is almost certainly
    // a misuse. The cap is checked in setData().
    static constexpr std::uint32_t kMaxDimension = 2048;

    OwnshipIconAtlas() noexcept = default;
    ~OwnshipIconAtlas() noexcept;

    OwnshipIconAtlas(const OwnshipIconAtlas&)            = delete;
    OwnshipIconAtlas& operator=(const OwnshipIconAtlas&) = delete;

    // JNI worker thread (no EGL). Validates inputs, copies the RGBA8
    // bytes into the CPU buffer, and arms the upload. Idempotent: a
    // second call with identical bytes is a no-op. A different-bytes
    // re-arm clears ready_ so the GL thread re-uploads on the next
    // ensureGlUploaded(). Returns false on null input, zero dimension,
    // or dimension above kMaxDimension.
    bool setData(const std::uint8_t* rgba,
                 std::uint32_t width, std::uint32_t height) noexcept;

    // GL thread. Lazy: if pixels_ are armed and the texture isn't
    // uploaded yet, generates a GL texture and uploads. Returns true
    // once a usable texture is available. Safe to call repeatedly —
    // returns immediately on warm frames.
    bool ensureGlUploaded() noexcept;

    // True once setData has succeeded. Pure accessor.
    bool hasData() const noexcept { return haveData_; }

    // True once both setData and ensureGlUploaded have succeeded.
    // The renderer skips the draw until this is true.
    bool isReady() const noexcept { return ready_; }

    // GL-thread accessor. The texture name (0 if not yet uploaded
    // or on host).
    std::uint32_t textureId() const noexcept { return textureId_; }

    // Texture dimensions (whatever was passed to setData). The
    // renderer does not use these; they exist for tests and the
    // status overlay.
    std::uint32_t width()  const noexcept { return width_;  }
    std::uint32_t height() const noexcept { return height_; }

    // GL-thread only. Releases the GL texture and clears all state.
    // Safe to call when nothing is allocated.
    void release() noexcept;

private:
    // 0 on host (no GL); a real GL texture name on the device. The
    // header keeps the field unconditionally so the `textureId()`
    // accessor and the host-build data-path tests compile either way.
    // Only the body of ensureGlUploaded() is gated on AVIATION_HOST_BUILD.
    std::uint32_t textureId_  = 0;
    std::uint32_t width_      = 0;
    std::uint32_t height_     = 0;
    bool          haveData_   = false;
    bool          ready_      = false;

    // CPU-side RGBA8 copy, mutated only by setData() (worker thread)
    // and read by ensureGlUploaded() (GL thread). The pattern is
    // "single writer (setData), single reader (ensureGlUploaded)" —
    // see the matching class comment for thread-safety rationale.
    std::vector<std::uint8_t> pixels_;
};

} // namespace aviation::geo
