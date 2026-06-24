/* jconfigint.h — vendored internal configuration header for
 * libjpeg-turbo 3.0.3 (Step 8 / Task 3).
 *
 * In an upstream build this file is produced by CMake's configure_file()
 * from jconfigint.h.in. We vendor a static copy here because we link
 * libjpeg-turbo's generic-C source files directly into our static lib
 * target without running the upstream CMake configure step.
 *
 * Settings chosen for our use:
 *   - BUILD = "3.0.3" (matches the upstream 3.0.3 release tag)
 *   - INLINE = "inline" — our consumer (the engine) compiles with
 *     -fno-exceptions -fno-rtti but inline is fine on both clang and g++.
 *   - HIDDEN = empty — we don't need symbol visibility hints; the static
 *     lib's symbols are linked privately into aviation_engine.so and the
 *     host test aviation_host.
 *   - THREAD_LOCAL = "__thread" — needed only by cjpeg/djpeg/turbojpeg
 *     code paths we do NOT vendor, but jinclude.h pulls this in
 *     unconditionally so we set a sensible value.
 *   - SIZEOF_SIZE_T = 8 — both our NDK targets (arm64-v8a, x86_64) and
 *     the host build are LP64/LLP64 with 8-byte size_t.
 *   - FALLTHROUGH = __attribute__((fallthrough)); — supported by both
 *     NDK r27 clang and MinGW g++.
 *   - WITH_SIMD left undefined (we didn't vendor any SIMD).
 */

#ifndef JCONFIGINT_INCLUDED
#define JCONFIGINT_INCLUDED

#define BUILD  "3.0.3"
#define HIDDEN
#define INLINE  inline
#define THREAD_LOCAL  __thread

#define PACKAGE_NAME  "libjpeg-turbo"
#define VERSION  "3.0.3"

#define SIZEOF_SIZE_T  8

/* HAVE_BUILTIN_CTZL / HAVE_INTRIN_H not strictly needed for the
 * vendored generic-C code paths, but jdhuff.h uses BITS_IN_JSAMPLE
 * conditional logic that depends on the WITH_SIMD ifdefs. */

#if defined(__has_attribute)
#if __has_attribute(fallthrough)
#define FALLTHROUGH  __attribute__((fallthrough));
#else
#define FALLTHROUGH
#endif
#else
#define FALLTHROUGH
#endif

#ifndef BITS_IN_JSAMPLE
#define BITS_IN_JSAMPLE  8
#endif

#undef C_ARITH_CODING_SUPPORTED
#undef D_ARITH_CODING_SUPPORTED
#undef WITH_SIMD

#if BITS_IN_JSAMPLE == 8
#define C_ARITH_CODING_SUPPORTED  1
#define D_ARITH_CODING_SUPPORTED  1
/* SIMD deliberately disabled; no SIMD assembly vendored. */
#endif

#endif /* JCONFIGINT_INCLUDED */