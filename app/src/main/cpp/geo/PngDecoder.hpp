// PngDecoder.hpp — PNG / JPEG → RGBA8 wrapper (Step 8 / Task 3)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy),
//            requirements_spec.md §3.2 (Bounded Execution Loops),
//            2026-06-24-step8-visible-tile-map.md §3 (geo/PngDecoder).
//
// Public interface is intentionally tiny: the per-frame draw path
// only needs to (a) sniff a tile's magic bytes and (b) decode the
// payload to RGBA8. All error handling uses setjmp/longjmp, never
// C++ exceptions (we compile with -fno-exceptions -fno-rtti).

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace aviation::geo {

class PngDecoder {
public:
    enum class Format { Unknown, PNG, JPEG };

    // Decode `bytes` (PNG or JPEG) to RGBA8. Returns false on parse
    // error. The output buffer is freshly allocated on success; the
    // caller is responsible for freeing it (the only allocation in
    // Step 8's hot path is here, on the cache-miss path, off the
    // per-frame draw loop).
    bool decode(const std::uint8_t* bytes, std::size_t len,
                std::vector<std::uint8_t>& rgbaOut,
                std::uint32_t& widthOut,
                std::uint32_t& heightOut) noexcept;

    // Sniff magic bytes. PNG: 89 50 4E 47 ... JPEG: FF D8 FF.
    // Returns Unknown for null/short inputs (so callers can safely call
    // sniff before decode).
    static Format sniff(const std::uint8_t* bytes, std::size_t len) noexcept;

private:
    // libpng + libjpeg-turbo backends; both no-throw.
    bool decodePng(const std::uint8_t* bytes, std::size_t len,
                   std::vector<std::uint8_t>& rgbaOut,
                   std::uint32_t& widthOut,
                   std::uint32_t& heightOut) noexcept;
    bool decodeJpeg(const std::uint8_t* bytes, std::size_t len,
                    std::vector<std::uint8_t>& rgbaOut,
                    std::uint32_t& widthOut,
                    std::uint32_t& heightOut) noexcept;
};

} // namespace aviation::geo
