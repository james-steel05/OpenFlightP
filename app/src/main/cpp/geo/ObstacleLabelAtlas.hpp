// ObstacleLabelAtlas.hpp — pre-baked 16x16 ASCII glyph atlas (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Provides a fixed glyph atlas (40 glyphs: 0-9 + A-Z + _ - . space)
// used by ObstacleRenderer to draw CAA-ID labels above each obstacle
// dot at zoom >= 11. The atlas is uploaded as a single 256x256 RGBA
// texture on init() (NDK only). On host, init() is a no-op and the
// host test exercises only the pure-logic half (glyphIndex + constants).
//
// 40 glyphs * 16 px * 16 px * 4 bytes = 40 KB raw; packed into a
// 256x256 texture = 256 KB VRAM.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aviation::geo {

class ObstacleLabelAtlas {
public:
    // 0-9 (10) + A-Z (26) + _ - . space (4) + ( ) (2) = 42 glyphs.
    static constexpr std::size_t kNumGlyphs     = 42;
    static constexpr std::size_t kGlyphSizePx   = 16;
    static constexpr std::size_t kAtlasSizePx   = 256;   // 16x16 grid of glyphs
    static constexpr std::size_t kMaxLabelChars = 24;

    ObstacleLabelAtlas() noexcept = default;
    ~ObstacleLabelAtlas() noexcept; // NDK: releases the texture; host: default.

    ObstacleLabelAtlas(const ObstacleLabelAtlas&)            = delete;
    ObstacleLabelAtlas& operator=(const ObstacleLabelAtlas&) = delete;

    // Returns the glyph index (0..kNumGlyphs-1) for the given ASCII
    // character. Case-insensitive. Unknown / non-printable returns 0
    // (the placeholder "dot" glyph). Pure function; host-buildable.
    static std::uint8_t glyphIndex(char c) noexcept;

    // Returns true once init() has succeeded. Always false on host.
    bool isReady() const noexcept { return ready_; }

    // NDK only: build the atlas texture. Returns true on success.
    // On host: returns false (no GL). Idempotent — safe to call once
    // at attach-time; subsequent calls are no-ops as long as the
    // texture is still owned by this atlas (see release()).
    bool init() noexcept;

    // NDK only: build the atlas texture with a 1-px outline baked
    // into each glyph (foreground = white, outline = black). Used
    // by Phase 2 aerodrome labels where the ICAO must read on top
    // of arbitrary map colours. Same texture size / layout as init();
    // the UV grid is identical so the existing label-vs-attribute
    // code in ObstacleRenderer can be reused verbatim. Returns true
    // on success. Idempotent: re-allocates the texture if needed.
    bool initOutlined() noexcept;

    // The GL texture name (uint32_t handle) created by init(). Returns
    // 0 on host or before init() has succeeded. The renderer binds this
    // for label draws.
    std::uint32_t textureId() const noexcept;

#if !defined(AVIATION_HOST_BUILD)
    // GL-thread-only. Releases the atlas texture. Safe to call when
    // the texture has already been released (idempotent).
    void release() noexcept;
#endif

private:
#if !defined(AVIATION_HOST_BUILD)
    std::uint32_t textureId_  = 0;
    std::uint32_t programId_  = 0;
    std::int32_t  colorLoc_   = -2; // -2 = "not yet resolved"; -1 = "not present"
    std::int32_t  samplerLoc_ = -2;
#endif
    bool ready_ = false;
};

} // namespace aviation::geo