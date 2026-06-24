# CMakeLists.txt — vendored libpng static lib (Step 8 / Task 3)
#
# Satisfies: docs/superpowers/plans/2026-06-24-step8-visible-tile-map.md
#            Task 3 — replace the Task 1 stub with the real libpng 1.6.43
#            source set. The lib is a generic-C build (no platform-specific
#            assembly) so it works on both NDK r27 clang and host MinGW g++.
#
# Source files are vendored under src/; public + generated config headers
# are vendored under include/. The static lib target name `png_static` is
# referenced from app/src/main/cpp/CMakeLists.txt.

add_library(png_static STATIC
    src/png.c
    src/pngerror.c
    src/pngget.c
    src/pngmem.c
    src/pngpread.c
    src/pngread.c
    src/pngrio.c
    src/pngrtran.c
    src/pngrutil.c
    src/pngset.c
    src/pngtrans.c
    src/pngwio.c
    src/pngwrite.c
    src/pngwtran.c
    src/pngwutil.c
)

# Public headers + the generated config header.
target_include_directories(png_static PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

# libpng 1.6 is plain C90; C11 is forward-compatible. The prebuilt
# pnglibconf.h activates the features our usage (decode RGBA8 PNGs)
# needs (PNG_READ_*, PNG_HANDLE_AS_UNKNOWN_SUPPORTED, etc.).
set_target_properties(png_static PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
)

# Match the engine-wide -fno-exceptions -fno-rtti policy. libpng uses
# setjmp/longjmp internally; disabling exceptions is fine because we
# never have an in-flight C++ exception to interfere with the longjmp.
target_compile_options(png_static PRIVATE
        -fno-exceptions
        -fno-rtti
)
