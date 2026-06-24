# CMakeLists.txt — vendored libpng static lib (Step 8 / Task 1)
#
# Satisfies: docs/superpowers/plans/2026-06-24-step8-visible-tile-map.md
#            Task 1 — Vendor libpng + libjpeg-turbo + miniz.
#
# Task 1 ships a single stub TU (png_stub.c) so the static lib target
# builds and links cleanly without dragging in the full libpng source.
# Task 3 will replace png_stub.c (and the placeholder headers under
# include/) with the real libpng 1.6.x source set.

add_library(png_static STATIC png_stub.c)

# Headers are exposed under include/ so that consumers can `#include <png.h>`.
target_include_directories(png_static PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

# C11 is sufficient for the stub; the real libpng uses C90 features so this
# setting is forward-compatible.
set_target_properties(png_static PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
)
