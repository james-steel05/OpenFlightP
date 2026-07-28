// SdfAtlas5x7.hpp — loader for the pre-baked 256x256 SDF atlas
//                   (Phase 2 follow-up: replaces the procedural-glyph
//                   label path with a real Signed Distance Field).
//
// One 5x7 ASCII font, 40 glyphs, 16-px cells in a 16x16 grid
// (256x256 = 64 KB raw, 256 KB VRAM with RGBA8). The atlas is
// generated offline by app/scripts/sdf_atlas_gen.py and shipped
// as app/src/main/assets/sdf_atlas.bin. This class is the
// runtime half: read the asset on the JNI worker thread, upload
// to GL on the GL thread, hand the texture handle to the
// AerodromeRenderer for the label draw.
//
// Per-pixel format (matches sdf_atlas_gen.py):
//   R = 255 if the pixel is inside a glyph body, 0 otherwise
//   G = 0
//   B = 0
//   A = clamped unsigned distance magnitude, 0 at the body edge,
//       255 (= 8 chamfer units) at the cell-pixel farthest from
//       any edge. The shader combines R (sign) and A (magnitude)
//       to do interior / outline-ring / far-outside classification.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace aviation::geo {

class SdfAtlas5x7 {
public:
    // Match the atlas generator's constants. The asset is exactly
    // kBytesExpected bytes long; any other size is a hard error
    // (caught at setData() and reported via the return value).
    static constexpr std::size_t kNumGlyphs    = 42;
    static constexpr std::size_t kGlyphSizePx  = 16;
    static constexpr std::size_t kAtlasSizePx  = 256;
    static constexpr std::size_t kBytesExpected =
        kAtlasSizePx * kAtlasSizePx * 4;  // RGBA8

    SdfAtlas5x7() noexcept = default;
    ~SdfAtlas5x7() noexcept;

    SdfAtlas5x7(const SdfAtlas5x7&)            = delete;
    SdfAtlas5x7& operator=(const SdfAtlas5x7&) = delete;

    // Called from the JNI worker thread (no EGL). Validates the
    // size, copies the bytes into a CPU-side buffer, and sets a
    // "have data" flag. The actual glTexImage2D upload happens
    // later from ensureGlUploaded() on the GL thread. Idempotent:
    // a second call with identical bytes is a no-op; with
    // different bytes, it overwrites the CPU buffer and re-arms
    // the upload.
    bool setData(const std::uint8_t* data, std::size_t size) noexcept;

    // GL-thread only. If setData() has been called since the last
    // upload, generates a texture and uploads the CPU buffer. On
    // success, clears the "have data" flag so subsequent calls
    // without new data are no-ops. Returns true on success. Safe
    // to call before setData() — returns false without doing
    // anything.
    bool ensureGlUploaded() noexcept;

    // True once both setData and ensureGlUploaded have succeeded.
    // Pure accessor (thread-safe to read; the underlying flag is
    // only mutated on the GL thread).
    bool isReady() const noexcept { return ready_; }

    // GL-thread only. The texture name (handle). 0 if not yet
    // uploaded or on host.
    std::uint32_t textureId() const noexcept { return textureId_; }

    // Cell pixel size (16). The shader multiplies v_local (in
    // [0,1]^2) by (kGlyphSizePx / kAtlasSizePx) to get the
    // within-cell UV offset from the cell origin.
    std::size_t cellPx() const noexcept { return kGlyphSizePx; }

    // Pure function. Given an ASCII character, return the UV
    // offset (in 0..1 texture coordinates) of the top-left corner
    // of its cell in the 16x16 atlas grid. The shader adds
    // v_local * (kGlyphSizePx / kAtlasSizePx) to this to sample
    // the right pixel. Host-callable.
    void uvOffsetForChar(char c, float& outU, float& outV) const noexcept;

    // GL-thread only. Releases the GL texture. Idempotent.
    void release() noexcept;

private:
    // GL-thread-owned state.
    std::uint32_t textureId_ = 0;
    bool          ready_     = false;

    // Owned by the JNI worker thread (mutated under setData) and
    // read by the GL thread (under ensureGlUploaded). The pattern
    // is "worker writes, GL reads" — see class comment for the
    // thread-safety rationale (single producer, single consumer,
    // the GL thread checks `haveData_` before reading `pixels_`).
    std::vector<std::uint8_t> pixels_;
    bool                      haveData_ = false;
};

} // namespace aviation::geo
