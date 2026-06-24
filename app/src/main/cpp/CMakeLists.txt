# CMakeLists.txt — Aviation Navigation Engine (M1 / Step 1)
#
# Satisfies: project_plan_scope.md §3 (Core Architecture Topology),
#            build_plan.md §2 (CMake Build Configuration),
#            requirements_spec.md §2 (C++20, CMake 3.22.1+).
#
# Directs the Android NDK to compile the C++20 navigation engine into a
# single shared object that the Kotlin/Java wrapper loads via JNI.

cmake_minimum_required(VERSION 3.22.1)

project("AviationNavigationEngine")

# C++20 is mandated by requirements_spec.md §2 ("Languages & Compilers").
# Exceptions and RTTI are disabled to keep the runtime minimal and the
# startup path deterministic (DO-178C DAL D memory-management style).
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Source File Collections.
# core/        — Engine execution loop and graphics context (Step 1 handshake lives here)
# storage/     — SQLite / MBTiles pipeline (Step 2)
# parser/      — OpenAir + obstacle CSV parsers (Step 3)
# geometry/    — Quadtree + Web Mercator (Step 3)
# geo/         — Camera + PngDecoder + TileCache + TileRenderer (Step 8)
# third_party/ — SQLite3 amalgamation (used by Step 2; included now so the
#                glob resolves once the file is dropped in without re-touching CMake).
#
# CONFIGURE_DEPENDS makes CMake re-evaluate the glob on every build — without
# it the source list is frozen at first configure time and newly added
# files are silently ignored until the .cxx/ cache is wiped.
file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS
        "native-lib.cpp"
        "core/*.cpp"
        "storage/*.cpp"
        "parser/*.cpp"
        "geometry/*.cpp"
        "geo/*.cpp"
        "terrain/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/sqlite/sqlite3.c"
)

# Shared Native Library compile target. The library name `aviation_engine`
# is the stable, well-known identifier referenced from
# System.loadLibrary("aviation_engine") in the Kotlin/Java wrapper.
add_library(aviation_engine SHARED ${ENGINE_SOURCES})

# SQLite3 compile-time configuration.
#   SQLITE_THREADSAFE=1        — multi-thread safety for the CacheManager worker
#   SQLITE_OMIT_LOAD_EXTENSION — DO-178C: no third-party extension loading
target_compile_definitions(aviation_engine PRIVATE
        SQLITE_THREADSAFE=1
        SQLITE_OMIT_LOAD_EXTENSION
)

# Include Path Identifiers — every sub-module reads its own header directory
# as well as the project-wide `cpp/` and `third_party/` roots.
target_include_directories(aviation_engine PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/core"
        "${CMAKE_CURRENT_SOURCE_DIR}/storage"
        "${CMAKE_CURRENT_SOURCE_DIR}/parser"
        "${CMAKE_CURRENT_SOURCE_DIR}/geometry"
        "${CMAKE_CURRENT_SOURCE_DIR}/geo"
        "${CMAKE_CURRENT_SOURCE_DIR}/terrain"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/sqlite"
        # earcut.hpp uses the upstream install layout: <mapbox/earcut.hpp>
        # resolves here, leaving `#include "parser/AirspaceTypes.hpp"` etc.
        # unaffected because those live directly under third_party-less paths.
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/earcut/include"
        # Step 8 / Task 1 — vendored tile-decode headers (libpng, libjpeg-turbo,
        # miniz). The static lib targets themselves are added below; only the
        # include directories are listed here so engine code can resolve
        # `<png.h>`, `<jpeglib.h>`, and `"miniz.h"`.
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/libpng/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/libjpeg-turbo/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/miniz"
)

# System NDK Library Linkage.
#   log     — Android logging (used by JNI handshake in Step 1)
#   android — Native activity / window glue
#   GLESv3  — OpenGL ES 3.0 renderer target (M1+)
find_library(log-lib log)
find_library(android-lib android)
find_library(gles3-lib GLESv3)
# EGL is needed for the RenderContext (Step 7 / M5). The header is in the
# NDK sysroot but the runtime libEGL.so is not auto-linked — wire it in
# explicitly.
find_library(egl-lib EGL)

# Third-party tile decode dependencies (Step 8 / Task 1).
# Each subdir defines its own static lib target; the targets are linked
# into aviation_engine below. Task 1 ships stub TUs for libpng /
# libjpeg-turbo; Task 3 replaces them with the real source sets. miniz
# is the real stb-style amalgamation (header + single C file).
set(THIRD_PARTY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party")
add_subdirectory("${THIRD_PARTY_ROOT}/libpng"        libpng_build)
add_subdirectory("${THIRD_PARTY_ROOT}/libjpeg-turbo" libjpeg_build)
add_subdirectory("${THIRD_PARTY_ROOT}/miniz"         miniz_build)

# Step 8 / Task 6 — the vendored libpng source set does not include the
# arm/ NEON-optimised TUs (filter_neon.c, palette_neon_intrinsics.c,
# init_neon.c). libpng's pngrtran.c / pngrutil.c reference the NEON
# symbols unconditionally when building for an arm* target. Suppress
# the NEON codepath at the preprocessor level so the link is satisfied
# by the generic C filter functions. The decode path is functionally
# identical — NEON only accelerates the post-decode palette / filter
# transforms.
target_compile_definitions(png_static PRIVATE PNG_ARM_NEON_OPT=0)

target_link_libraries(aviation_engine
        ${log-lib}
        ${android-lib}
        ${gles3-lib}
        ${egl-lib}
        png_static
        jpeg_static
        miniz_static
        # libpng references zlib symbols (deflate, inflate, crc32, adler32,
        # deflateInit2, inflateInit2, deflateEnd, inflateEnd, deflateReset,
        # inflateReset). On host the test harness links the system zlib
        # explicitly; on device we link the NDK's libz.so. miniz is kept
        # in the link list for future tile-decode paths that may use it
        # directly (mz_* symbols are not link-time referenced here).
        z
)
