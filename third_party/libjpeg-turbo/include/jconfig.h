/* jconfig.h — vendored configuration header for libjpeg-turbo 3.0.3
 * (Step 8 / Task 3).
 *
 * In an upstream build this file is produced by CMake's configure_file()
 * from jconfig.h.in. We vendor a static copy here because we are linking
 * the libjpeg-turbo source files directly into our static lib target
 * without running the upstream CMake configure step.
 *
 * Settings chosen for our use:
 *   - JPEG_LIB_VERSION = 62 (default libjpeg API/ABI; we don't need the
 *     newer v7/v8 API surface)
 *   - 8-bit samples only (BITS_IN_JSAMPLE = 8)
 *   - Arithmetic coding ENABLED (jaricom/jcarith/jdarith are vendored)
 *   - SIMD DISABLED — we vendor only generic C sources, no SIMD assembly.
 *   - MEM_SRCDST_SUPPORTED enabled (needed by jpeg_mem_src).
 *   - No Windows-specific boolean/INT32 typedefs (we target NDK/Android
 *     primarily; host build is MinGW g++ which already supplies those
 *     types via its system headers).
 *   - RIGHT_SHIFT_IS_UNSIGNED undefined — modern NDK clang / host g++
 *     both implement signed shifts correctly.
 */

#ifndef JCONFIG_INCLUDED
#define JCONFIG_INCLUDED

#define JPEG_LIB_VERSION  62
#define LIBJPEG_TURBO_VERSION  "3.0.3"
#define LIBJPEG_TURBO_VERSION_NUMBER  3003

#define C_ARITH_CODING_SUPPORTED  1
#define D_ARITH_CODING_SUPPORTED  1
#define MEM_SRCDST_SUPPORTED  1

/* SIMD is disabled by design: we don't vendor any SIMD assembly. */
/* #undef WITH_SIMD */

#ifndef BITS_IN_JSAMPLE
#define BITS_IN_JSAMPLE  8
#endif

/* We are not on _WIN32 in the NDK target. If the host build (MinGW)
 * does define _WIN32, we still rely on the platform typedefs (rpcndr.h
 * etc.) so don't shadow them. */
#if defined(_WIN32) && !defined(__MINGW32__)
/* MSVC build (unused — host build uses MinGW). */
#undef RIGHT_SHIFT_IS_UNSIGNED
#ifndef __RPCNDR_H__
typedef unsigned char boolean;
#endif
#define HAVE_BOOLEAN
#if !(defined(_BASETSD_H_) || defined(_BASETSD_H))
typedef short INT16;
typedef signed int INT32;
#endif
#define XMD_H
#else
/* NDK clang / MinGW g++ : signed shifts are signed. */
#undef RIGHT_SHIFT_IS_UNSIGNED
#endif

#endif /* JCONFIG_INCLUDED */