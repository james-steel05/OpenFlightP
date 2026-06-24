// jinit_12_16_stubs.c — 12-bit / 16-bit jinit_ stubs (Step 8 / Task 3).
//
// The libjpeg-turbo upstream CMakeLists.txt compiles a SEPARATE jpeg12
// and jpeg16 library that provides 12-bit and 16-bit-precision variants
// of the master initialization functions (j12init_1pass_quantizer,
// j16init_color_deconverter, etc.). These functions are only called when
// cinfo->data_precision == 12 or == 16 — paths our 8-bit-only build
// never enters.
//
// We do NOT vendor the jpeg12 / jpeg16 libraries (they would add ~30
// more TUs of lossy compression code). Instead we provide weak stubs
// that abort with a clear error message. If our code ever calls one of
// these, we have a bug to fix in the path that selected 12/16-bit.
//
// References (see upstream libjpeg-turbo-3.0.3/CMakeLists.txt):
//   - JPEG12_SOURCES: j12init_2pass_quantizer, j12init_1pass_quantizer,
//     j12init_merged_upsampler, j12init_color_converter, etc.
//   - JPEG16_SOURCES: j16init_color_deconverter, j16init_upsampler,
//     j16init_d_post_controller, j16init_lossless_decompressor, etc.

#include <stdio.h>
#include <stdlib.h>

#include "jpeglib.h"

#define DEFINE_STUB(name) \
    GLOBAL(void) \
    name(j_decompress_ptr cinfo) { \
        (void)cinfo; \
        fprintf(stderr, "libjpeg-turbo stub: " #name \
                " called but 12/16-bit support not vendored (Step 8 / " \
                "Task 3). Aborting.\n"); \
        abort(); \
    }

#define DEFINE_STUB_C(cinfo_type, name) \
    GLOBAL(void) \
    name(cinfo_type cinfo) { \
        (void)cinfo; \
        fprintf(stderr, "libjpeg-turbo stub: " #name \
                " called but 12/16-bit support not vendored (Step 8 / " \
                "Task 3). Aborting.\n"); \
        abort(); \
    }

// 12-bit stubs (called from jdmaster.c when data_precision == 12).
DEFINE_STUB(j12init_1pass_quantizer)
DEFINE_STUB(j12init_2pass_quantizer)
DEFINE_STUB(j12init_merged_upsampler)
DEFINE_STUB(j12init_color_deconverter)
DEFINE_STUB(j12init_upsampler)
DEFINE_STUB(j12init_d_post_controller)
DEFINE_STUB(j12init_lossless_decompressor)
DEFINE_STUB(j12init_d_diff_controller)
DEFINE_STUB(j12init_inverse_dct)
DEFINE_STUB(j12init_d_coef_controller)
DEFINE_STUB(j12init_d_main_controller)
DEFINE_STUB(j12init_color_converter)
DEFINE_STUB(j12init_downsampler)
DEFINE_STUB(j12init_forward_dct)
DEFINE_STUB(j12init_c_coef_controller)
DEFINE_STUB(j12init_c_diff_controller)
DEFINE_STUB(j12init_c_main_controller)
DEFINE_STUB(j12init_c_prep_controller)
DEFINE_STUB(j12init_lossless_compressor)

// 16-bit stubs (called from jdmaster.c when data_precision == 16).
DEFINE_STUB(j16init_color_deconverter)
DEFINE_STUB(j16init_upsampler)
DEFINE_STUB(j16init_d_post_controller)
DEFINE_STUB(j16init_lossless_decompressor)
DEFINE_STUB(j16init_d_diff_controller)
DEFINE_STUB(j16init_d_main_controller)
DEFINE_STUB(j16init_color_converter)
DEFINE_STUB(j16init_downsampler)
DEFINE_STUB(j16init_c_diff_controller)
DEFINE_STUB(j16init_c_main_controller)
DEFINE_STUB(j16init_c_prep_controller)
DEFINE_STUB(j16init_lossless_compressor)
