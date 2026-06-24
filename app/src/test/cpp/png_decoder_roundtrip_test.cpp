// png_decoder_roundtrip_test.cpp — host-side roundtrip check for
// PngDecoder (Step 8 / Task 3).
//
// Verifies:
//   1. sniff() correctly identifies PNG and JPEG magic bytes.
//   2. decode() roundtrips an in-memory 2x2 RGBA8 PNG built by
//      libpng's write-to-memory API.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <png.h>

#include "geo/PngDecoder.hpp"

using aviation::geo::PngDecoder;

namespace {

int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

// libpng memio writer state.
struct MemWriter {
    std::vector<std::uint8_t>* out;
    std::size_t pos = 0;
};

void memWrite(png_structp png_ptr, png_bytep data, png_size_t length) {
    auto* w = reinterpret_cast<MemWriter*>(png_get_io_ptr(png_ptr));
    if (w->pos + length > w->out->size()) {
        w->out->resize(w->pos + length);
    }
    std::memcpy(w->out->data() + w->pos, data, length);
    w->pos += length;
}
void memFlush(png_structp /*png_ptr*/) {}

// Build a tiny 2x2 RGBA8 PNG of solid red pixels, returned via
// `out`. Returns false on encode failure.
bool encodeTinyPng(std::vector<std::uint8_t>& out) {
    out.clear();
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING,
                                              nullptr, nullptr, nullptr);
    if (png == nullptr) return false;
    png_infop info = png_create_info_struct(png);
    if (info == nullptr) {
        png_destroy_write_struct(&png, nullptr);
        return false;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        return false;
    }

    MemWriter writer{&out, 0};
    png_set_write_fn(png, &writer, memWrite, memFlush);

    // 2x2, 8-bit RGBA, no interlace.
    png_set_IHDR(png, info, 2, 2, 8,
                 PNG_COLOR_TYPE_RGBA,
                 PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT,
                 PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    // Solid red: R=255, G=0, B=0, A=255.
    const std::uint8_t pixels[2 * 2 * 4] = {
        255, 0, 0, 255,
        255, 0, 0, 255,
        255, 0, 0, 255,
        255, 0, 0, 255,
    };
    png_bytep rowPtrs[2] = {
        const_cast<png_bytep>(pixels),
        const_cast<png_bytep>(pixels + 8),
    };
    png_write_image(png, rowPtrs);
    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    return !out.empty();
}

} // namespace

int main() {
    // (1) sniff() detects PNG and JPEG magic.
    const std::uint8_t pngMagic[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    const std::uint8_t jpgMagic[3] = {0xFF, 0xD8, 0xFF};
    CHECK(PngDecoder::sniff(pngMagic, 8) == PngDecoder::Format::PNG, "PNG magic");
    CHECK(PngDecoder::sniff(jpgMagic, 3) == PngDecoder::Format::JPEG, "JPEG magic");
    CHECK(PngDecoder::sniff(nullptr, 0) == PngDecoder::Format::Unknown, "null -> Unknown");
    CHECK(PngDecoder::sniff(jpgMagic, 2) == PngDecoder::Format::Unknown, "short -> Unknown");

    // (2) decode() roundtrips a PNG.
    std::vector<std::uint8_t> encoded;
    CHECK(encodeTinyPng(encoded), "encode test PNG");
    CHECK(!encoded.empty(), "encoded PNG not empty");
    std::vector<std::uint8_t> decoded;
    std::uint32_t w = 0, h = 0;
    PngDecoder dec;
    CHECK(dec.decode(encoded.data(), encoded.size(), decoded, w, h),
          "decode succeeds");
    CHECK(w == 2 && h == 2, "size 2x2");
    CHECK(decoded.size() == 2u * 2u * 4u, "RGBA8 byte count");

    // (3) All pixels are solid red.
    bool allRed = true;
    for (std::size_t i = 0; i < decoded.size(); i += 4) {
        if (decoded[i] != 255 || decoded[i + 1] != 0 ||
            decoded[i + 2] != 0 || decoded[i + 3] != 255) {
            allRed = false;
            break;
        }
    }
    CHECK(allRed, "all pixels solid red");

    // (4) decode() rejects garbage.
    const std::uint8_t garbage[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::vector<std::uint8_t> rejected;
    std::uint32_t rw = 99, rh = 99;
    CHECK(!dec.decode(garbage, 16, rejected, rw, rh),
          "garbage rejected");
    CHECK(rw == 0 && rh == 0, "garbage clears outputs");

    // (5) decode() rejects null/empty.
    std::vector<std::uint8_t> rejected2;
    CHECK(!dec.decode(nullptr, 0, rejected2, rw, rh),
          "null rejected");
    CHECK(!dec.decode(garbage, 0, rejected2, rw, rh),
          "len=0 rejected");

    if (g_failures) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "png_decoder_roundtrip_test: all checks passed\n");
    return 0;
}