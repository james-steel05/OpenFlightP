# CMakeLists.txt — vendored miniz static lib (Step 8 / Task 1)
#
# Satisfies: docs/superpowers/plans/2026-06-24-step8-visible-tile-map.md
#            Task 1 — Vendor libpng + libjpeg-turbo + miniz.
#
# miniz ships as a single stb-style amalgamation file: the .c file
# doubles as both the header (lines ~1-892, guarded by
# `#ifndef MINIZ_HEADER_INCLUDED`) and the implementation (lines ~895+,
# guarded by `#ifndef MINIZ_HEADER_FILE_ONLY`).
#
# Layout here:
#   miniz.h — copy of miniz.c with `#define MINIZ_HEADER_FILE_ONLY`
#             prepended so #include "miniz.h" exposes only the public API.
#   miniz.c — the raw amalgamated file. Compiling this TU yields the
#             implementation; consumers that #include miniz.h see only
#             declarations, so there's exactly one implementation TU
#             in the final link.
#
# This satisfies the brief's "single TU" requirement while keeping the
# header/impl split that the engine's PngDecoder / future MBTiles path
# expects when it #includes the public API.

add_library(miniz_static STATIC miniz.c)

# Consumers #include "miniz.h" — add this directory to the consumer's
# include path via target_link_libraries(... miniz_static) below.
target_include_directories(miniz_static PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

set_target_properties(miniz_static PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
)
