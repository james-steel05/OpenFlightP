// PngDecoder.cpp — PNG / JPEG → RGBA8 wrapper (Step 8 / Task 3)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy),
//            requirements_spec.md §3.2 (Bounded Execution Loops).
//
// We use libpng + libjpeg-turbo's standard longjmp-based error paths
// (no C++ exceptions — we compile with -fno-exceptions). The libpng
// path uses png_set_error_fn with a per-call context struct that
// carries the jmp_buf; the error function longjmps back to the
// setjmp site. The libjpeg-turbo path uses jpeg_std_error with a
// JpegErrorMgr that carries its own jmp_buf.

#include "geo/PngDecoder.hpp"

#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <png.h>
#include <jpeglib.h>

#if defined(AVIATION_HOST_BUILD)
#include "test_helpers.hpp"
#endif
#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#endif

namespace aviation::geo {

namespace {

// libpng error handler: longjmp back to the caller via the per-call
// context struct. Without a context, libpng has nowhere to longjmp to
// and the program would terminate via abort() inside libpng.
struct PngErrorCtx {
    jmp_buf jmp;
};
void pngError(png_structp png_ptr, png_const_charp msg) {
    auto* ctx = reinterpret_cast<PngErrorCtx*>(png_get_error_ptr(png_ptr));
    std::fprintf(stderr, "libpng error: %s\n", msg);
    if (ctx) longjmp(ctx->jmp, 1);
}
void pngWarning(png_structp /*png_ptr*/, png_const_charp msg) {
    std::fprintf(stderr, "libpng warning: %s\n", msg);
}

// libjpeg-turbo error handler: same shape.
struct JpegErrorMgr {
    struct jpeg_error_mgr pub;
    jmp_buf jmp;
};
void jpegError(j_common_ptr cinfo) {
    auto* err = reinterpret_cast<JpegErrorMgr*>(cinfo->err);
    std::fprintf(stderr, "libjpeg error: %d\n", err->pub.msg_code);
    longjmp(err->jmp, 1);
}

} // namespace

PngDecoder::Format PngDecoder::sniff(const std::uint8_t* bytes,
                                      std::size_t len) noexcept {
    if (bytes == nullptr || len < 3) return Format::Unknown;
    // PNG: 89 50 4E 47 0D 0A 1A 0A (we check the 4-byte prefix; full
    // 8-byte check is also valid).
    if (len >= 4 &&
        bytes[0] == 0x89 && bytes[1] == 0x50 &&
        bytes[2] == 0x4E && bytes[3] == 0x47) {
        return Format::PNG;
    }
    // JPEG: FF D8 FF.
    if (bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
        return Format::JPEG;
    }
    return Format::Unknown;
}

bool PngDecoder::decode(const std::uint8_t* bytes, std::size_t len,
                        std::vector<std::uint8_t>& rgbaOut,
                        std::uint32_t& widthOut,
                        std::uint32_t& heightOut) noexcept {
    rgbaOut.clear();
    widthOut = 0;
    heightOut = 0;
    if (bytes == nullptr || len == 0) return false;
    const Format fmt = sniff(bytes, len);
    if (fmt == Format::Unknown) return false;

    if (fmt == Format::PNG)  return decodePng(bytes, len, rgbaOut, widthOut, heightOut);
    return decodeJpeg(bytes, len, rgbaOut, widthOut, heightOut);
}

bool PngDecoder::decodePng(const std::uint8_t* bytes, std::size_t len,
                           std::vector<std::uint8_t>& rgbaOut,
                           std::uint32_t& widthOut,
                           std::uint32_t& heightOut) noexcept {
    PngErrorCtx errCtx;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING,
                                             &errCtx, pngError, pngWarning);
    if (png == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, "PngDecoder", "decodePng: png_create_read_struct FAILED");
        return false;
    }
    png_infop info = png_create_info_struct(png);
    if (info == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, "PngDecoder", "decodePng: png_create_info_struct FAILED");
        png_destroy_read_struct(&png, nullptr, nullptr);
        return false;
    }

    if (setjmp(errCtx.jmp) != 0) {
        // Error path: libpng already emitted the error message;
        // tear down and return false.
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }

    // Custom read-from-memory shim.
    struct MemReader {
        const std::uint8_t* p;
        std::size_t len;
        std::size_t pos = 0;
    };
    MemReader reader{bytes, len};
    png_set_read_fn(png, &reader,
        [](png_structp png_ptr, png_bytep outBytes, png_size_t want) {
            auto* r = reinterpret_cast<MemReader*>(png_get_io_ptr(png_ptr));
            const std::size_t avail = (r->pos < r->len) ? (r->len - r->pos) : 0;
            const png_size_t take = (want < avail) ? want : avail;
            if (take > 0) {
                std::memcpy(outBytes, r->p + r->pos, take);
                r->pos += take;
            }
            // Zero-fill any short read (EOF).
            for (png_size_t i = take; i < want; ++i) outBytes[i] = 0;
        });

    png_read_info(png, info);

    // Force 8-bit RGBA. png_set_expand promotes palette / grayscale /
    // tRNS to 8-bit RGB+A; png_set_filler pads RGB to RGBA.
    png_set_expand(png);
    png_set_strip_16(png);
    png_set_gray_to_rgb(png);
    png_set_palette_to_rgb(png);
    png_set_tRNS_to_alpha(png);
    png_set_filler(png, 0xFF, PNG_FILLER_AFTER);

    png_read_update_info(png, info);
    widthOut  = static_cast<std::uint32_t>(png_get_image_width(png, info));
    heightOut = static_cast<std::uint32_t>(png_get_image_height(png, info));
    const std::size_t rowBytes = static_cast<std::size_t>(png_get_rowbytes(png, info));
    // Guard: rowBytes must be at least widthOut * 4 for 8-bit RGBA.
    if (widthOut == 0 || heightOut == 0 ||
        rowBytes < widthOut * 4u) {
        png_destroy_read_struct(&png, &info, nullptr);
        return false;
    }
    // Allocate EXACTLY rowBytes * heightOut (libpng pads rows; we must
    // match what png_read_image writes, NOT widthOut * 4, to avoid a
    // heap buffer overflow when rowBytes > widthOut * 4).
    rgbaOut.assign(rowBytes * heightOut, 0);
    std::vector<png_bytep> rowPtrs(heightOut);
    for (std::uint32_t y = 0; y < heightOut; ++y) {
        rowPtrs[y] = rgbaOut.data() + static_cast<std::size_t>(y) * rowBytes;
    }
    png_read_image(png, rowPtrs.data());
    png_destroy_read_struct(&png, &info, nullptr);
    return true;
}

bool PngDecoder::decodeJpeg(const std::uint8_t* bytes, std::size_t len,
                            std::vector<std::uint8_t>& rgbaOut,
                            std::uint32_t& widthOut,
                            std::uint32_t& heightOut) noexcept {
    jpeg_decompress_struct cinfo;
    JpegErrorMgr jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpegError;
    if (setjmp(jerr.jmp) != 0) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, const_cast<unsigned char*>(bytes),
                 static_cast<unsigned long>(len));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    cinfo.out_color_space = JCS_EXT_RGBA;
    jpeg_start_decompress(&cinfo);
    widthOut  = static_cast<std::uint32_t>(cinfo.output_width);
    heightOut = static_cast<std::uint32_t>(cinfo.output_height);
    if (widthOut == 0 || heightOut == 0) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    rgbaOut.assign(static_cast<std::size_t>(widthOut) * heightOut * 4u, 0);
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = rgbaOut.data() +
                       static_cast<std::size_t>(cinfo.output_scanline) *
                       widthOut * 4u;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    return true;
}

} // namespace aviation::geo
