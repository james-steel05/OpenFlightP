# CMakeLists.txt — vendored libjpeg-turbo 3.0.3 static lib (Step 8 / Task 3)
#
# Satisfies: docs/superpowers/plans/2026-06-24-step8-visible-tile-map.md
#            Task 3 — replace the Task 1 stub with the real libjpeg-turbo
#            source set. We vendor ONLY the core libjpeg library sources
#            (jaricom/j* etc.) — no cjpeg/djpeg/turbojpeg/jpegtran/tjbench
#            /tjunittest/etc., no SIMD assembly. Generic-C build works on
#            both NDK r27 clang and host MinGW g++.
#
# CONFIGURE_DEPENDS re-runs the glob on every build so newly added .c
# files are picked up without wiping the .cxx/ cache.

file(GLOB JPEG_TURBO_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
)

add_library(jpeg_static STATIC ${JPEG_TURBO_SOURCES})

# Public headers + the vendored config headers (jconfig.h, jconfigint.h,
# jversion.h) that an upstream build would generate via configure_file().
target_include_directories(jpeg_static PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

# libjpeg-turbo is plain C; C11 is forward-compatible with the C90
# source set.
set_target_properties(jpeg_static PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
)

# Match the engine-wide -fno-exceptions -fno-rtti policy. libjpeg-turbo
# uses setjmp/longjmp internally; disabling exceptions is fine because
# we never have an in-flight C++ exception to interfere.
target_compile_options(jpeg_static PRIVATE
        -fno-exceptions
        -fno-rtti
)

# Suppress warnings that arise from libjpeg-turbo's vendored code on
# modern clang (NDK r27). These are noise; the upstream library is
# correct C, just dated.
target_compile_options(jpeg_static PRIVATE
        -Wno-deprecated-declarations
        -Wno-unused-but-set-variable
        -Wno-implicit-fallthrough
        -Wno-stringop-overflow
        -Wno-stringop-overread
        -Wno-array-bounds
)
