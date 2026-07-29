# Host-side test harness for tessellator + OpenAir parser.
# This file is intentionally separate from app/src/main/cpp/CMakeLists.txt;
# it builds a small subset of the engine against the system g++ so we can
# iterate on the algorithms without paying the NDK round-trip cost.
#
# Satisfies: build_plan.md §3 Step 4 ("Build high-coverage integration
#            tests to verify that complex airspace boundaries ... process
#            into stable, deterministic vertex collections without
#            crashing the runtime loop.")
#
# Build with:
#   cmake -S app/src/test/cpp -B app/src/test/cpp/build -G Ninja
#   cmake --build app/src/test/cpp/build
#   ctest --test-dir app/src/test/cpp/build --output-on-failure

cmake_minimum_required(VERSION 3.22.1)
project(aviation_engine_host_tests C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Source list — intentionally excludes native-lib.cpp, sqlite3.c, and
# all storage/ files (those are exercised by the Android build).
set(HOST_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/core/VertexBuffer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/core/Engine.cpp"
    # Renderer.cpp is already structured for dual build via the
    # AVIATION_HOST_BUILD guard (Step 5 anticipates a host path that
    # includes it without <GLES3/gl3.h>).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/core/Renderer.cpp"
    # RenderContext.cpp pulls in <EGL/egl.h> and is NDK-only; provide
    # a minimal no-op stub so Engine.cpp's GlState (which holds a
    # RenderContext by value) still links on the host.
    "${CMAKE_CURRENT_SOURCE_DIR}/render_context_host_stub.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/Tessellator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/Quadtree.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/WebMercator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/Camera.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/PngDecoder.cpp"
    # Step 8 / Task 4 — TileCache's GL path is gated by AVIATION_HOST_BUILD;
    # link the host GL stub so the host build can resolve glGenTextures etc.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/TileCache.cpp"
    # Step 13 — async tile fetch. Host build exercises the queue
    # contract (no worker thread). The worker's main.cpp entry point
    # is gated by AVIATION_HOST_BUILD so it only links on Android.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/TileFetchQueue.cpp"
    # Step 8 / Task 5 — TileRenderer's GL path is also gated; host build
    # exercises only the visible-tile picker.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/TileRenderer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/gl_host_stub.cpp"
    # Step 9 / Task 2 — AirspaceStore parses + tessellates + indexes
    # airspaces into a Quadtree.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/AirspaceStore.cpp"
    # Step 9 / Task 3 — AirspaceRenderer's GL path is gated by
    # AVIATION_HOST_BUILD; host build exercises only the color-mapping
    # functions.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/AirspaceRenderer.cpp"
    # Step 10 / Task 2 — ObstacleStore parses + Quadtree-indexes obstacles;
    # host build exercises the color map + visibleIds path.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/ObstacleStore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/OpenAirParser.cpp"
    # Step 10 / Task 2 — ObstacleStore consumes the existing parser/ObstacleParser.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/ObstacleParser.cpp"
    # Step 10 / Task 3 — ObstacleLabelAtlas pure-logic half (host-buildable);
    # the GL upload is exercised on-device in Task 4.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/ObstacleLabelAtlas.cpp"
    # Step 10 / Task 4 — ObstacleRenderer's GL path is gated by
    # AVIATION_HOST_BUILD; host build exercises only the zoom-cull +
    # cap logic (and the atlas stubs).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/ObstacleRenderer.cpp"
    # Step 12 / Task 1 — OwnshipStore is thread-safe state only (no GL).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/OwnshipStore.cpp"
    # Step 12 (resumed) — OwnshipRenderer's GL body is gated by
    # AVIATION_HOST_BUILD; host build exercises the VBO build + the
    # rotation math via the public vertexBuf_ member.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/OwnshipRenderer.cpp"
    # Step 12 (resumed) — OwnshipIconAtlas loader. CPU-side
    # validation (dimension cap, RGBA8 memcpy) is host-buildable;
    # the glTexImage2D upload is gated by AVIATION_HOST_BUILD.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/OwnshipIconAtlas.cpp"
    # Step 12 / Task 2 — OwnshipTracker applies follow + orientation
    # transforms to Camera. No GL.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/core/OwnshipTracker.cpp"
    # Phase 2 — aerodrome / helistop overlay. Parser + store are pure
    # logic; the renderer's GL path is gated by AVIATION_HOST_BUILD.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/AerodromeParser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/AerodromeStore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/AerodromeRenderer.cpp"
    # Phase 2 follow-up — SDF font loader. CPU-side validation (size
    # check, glyph-to-cell UV math) is host-buildable; the glTexImage2D
    # upload path is gated by AVIATION_HOST_BUILD.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/SdfAtlas5x7.cpp"
    # Phase E — Navaid (VOR/DME/NDB) overlay. Parser + store are pure
    # logic; the renderer's GL path is gated by AVIATION_HOST_BUILD.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/NavaidParser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/NavaidStore.cpp"
)

add_library(aviation_host STATIC ${HOST_SOURCES})

target_include_directories(aviation_host PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/core"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo"
    # app/src/test/cpp -> app/src/test -> app/src -> app -> repo root
    # -> third_party/earcut/include
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/earcut/include"
    # Step 8 / Task 3 — vendored tile-decode headers, exposed so
    # PngDecoder.cpp (in HOST_SOURCES) can `#include <png.h>` and
    # `<jpeglib.h>`. The static lib targets for the same sources are
    # built separately below (png_decoder_host_libs).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/libpng/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/libjpeg-turbo/include"
)
# On the host build, libpng's pngstruct.h #includes <zlib.h>. The
# default MinGW include path provides the system zlib.h; we do NOT
# put miniz in the search path here (the engine never calls into zlib
# directly — only libpng does, and only via png_decoder_host_libs).

# Define AVIATION_HOST_BUILD so Renderer.cpp (and any other dual-build
# translation unit in core/) compiles its host-only code path. The
# NDK build does NOT define this; host build does. ShaderProgram.cpp
# and RenderContext.cpp are NOT in HOST_SOURCES and remain NDK-only.
target_compile_definitions(aviation_host PUBLIC AVIATION_HOST_BUILD=1)

# Match the Android build's exception / RTTI policy.
target_compile_options(aviation_host PRIVATE -fno-exceptions -fno-rtti)

enable_testing()

add_executable(tessellator_test tessellator_test.cpp)
target_link_libraries(tessellator_test PRIVATE aviation_host)
add_test(NAME tessellator_test COMMAND tessellator_test)

add_executable(openair_parse_test openair_parse_test.cpp)
target_link_libraries(openair_parse_test PRIVATE aviation_host)
add_test(NAME openair_parse_test COMMAND openair_parse_test)

add_executable(webmercator_test webmercator_test.cpp)
target_link_libraries(webmercator_test PRIVATE aviation_host)
add_test(NAME webmercator_test COMMAND webmercator_test)

add_executable(vertex_buffer_test vertex_buffer_test.cpp)
target_link_libraries(vertex_buffer_test PRIVATE aviation_host)
add_test(NAME vertex_buffer_test COMMAND vertex_buffer_test)

add_executable(engine_tick_test engine_tick_test.cpp)
target_link_libraries(engine_tick_test PRIVATE aviation_host)
add_test(NAME engine_tick_test COMMAND engine_tick_test)

add_executable(camera_projection_test camera_projection_test.cpp)
target_link_libraries(camera_projection_test PRIVATE aviation_host)
add_test(NAME camera_projection_test COMMAND camera_projection_test)

# regional_downloader_test needs sqlite3 (for sqlite3_exec / sqlite3_free
# used inline to set up the schema) and SqliteDb.cpp (for the SqliteDb
# destructor / openReadWrite / openReadOnly symbols). We package them
# into a static library so the archive (not a single object file)
# handles circular symbol resolution between the amalgamation and the
# thin wrapper. The Android build compiles the same two source files
# into the same shared object; this just re-uses them for the host test.
#   app/src/test/cpp -> app/src/test -> app/src -> app -> repo root -> third_party
#
# Tell CMake sqlite3.c is C source, not C++ — without this CMake
# silently drops it from the build because the project is CXX-only.
set(SQLITE_AMALGAMATION
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/sqlite/sqlite3.c")
set_source_files_properties(${SQLITE_AMALGAMATION}
    PROPERTIES LANGUAGE C)
add_library(regional_host_sqlite STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/storage/SqliteDb.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/WebMercator.cpp"
    ${SQLITE_AMALGAMATION})
target_include_directories(regional_host_sqlite PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/storage"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/sqlite"
)
target_compile_definitions(regional_host_sqlite PUBLIC
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
)
target_compile_options(regional_host_sqlite PRIVATE -fno-exceptions -fno-rtti)

add_executable(regional_downloader_test regional_downloader_test.cpp)
target_link_libraries(regional_downloader_test PRIVATE regional_host_sqlite)
add_test(NAME regional_downloader_test COMMAND regional_downloader_test)

# Step 8 / Task 3 — host-side static libs for the vendored libpng and
# libjpeg-turbo. The Android build compiles the same source files into
# png_static / jpeg_static via third_party/.../CMakeLists.txt; for the
# host build we compile them here into a single host static lib so the
# png_decoder_roundtrip_test can link libpng's write API + libjpeg's
# memio API. (The host build does not call add_subdirectory() on the
# third_party subdirs because those subdirs were written for the NDK
# toolchain.)
#
#   app/src/test/cpp -> app/src/test -> app/src -> app -> repo root
#   -> third_party/libpng/src
#   -> third_party/libjpeg-turbo/src
file(GLOB PNG_TURBO_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/libpng/src/*.c"
)
file(GLOB JPEG_TURBO_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/libjpeg-turbo/src/*.c"
)

# Tell CMake the .c files are C source, not C++ — without this CMake
# silently drops them from the build because the project is CXX-only.
set_source_files_properties(${PNG_TURBO_SOURCES} ${JPEG_TURBO_SOURCES}
    PROPERTIES LANGUAGE C)

add_library(png_decoder_host_libs STATIC
    ${PNG_TURBO_SOURCES}
    ${JPEG_TURBO_SOURCES}
)
target_include_directories(png_decoder_host_libs PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/libpng/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/libjpeg-turbo/include"
)
target_compile_definitions(png_decoder_host_libs PUBLIC
    _CRT_SECURE_NO_DEPRECATE
)
target_compile_options(png_decoder_host_libs PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>
    -Wno-deprecated-declarations
    -Wno-unused-but-set-variable
    -Wno-implicit-fallthrough
    -Wno-stringop-overflow
    -Wno-stringop-overread
    -Wno-array-bounds
)
# The jconfigint.h / jversion.h headers are in the include/ subdir
# alongside jconfig.h, so the include path set above is sufficient.

# libpng needs zlib. On the host we link against the system zlib
# (MinGW ships libz.a); the NDK build provides zlib via miniz
# (see third_party/miniz/CMakeLists.txt). The system zlib has the
# exact API signature libpng expects (size_t fields in z_stream,
# uInt-sized allocator params).
find_library(ZLIB_LIB NAMES z libz)
if(NOT ZLIB_LIB)
    message(FATAL_ERROR "System zlib not found; png_decoder_roundtrip_test needs it.")
endif()

add_executable(png_decoder_roundtrip_test png_decoder_roundtrip_test.cpp)
target_link_libraries(png_decoder_roundtrip_test PRIVATE
    aviation_host
    png_decoder_host_libs
    ${ZLIB_LIB}
)
add_test(NAME png_decoder_roundtrip_test COMMAND png_decoder_roundtrip_test)

# Step 8 / Task 4 — host-side LRU eviction test for TileCache.
add_executable(tile_cache_eviction_test tile_cache_eviction_test.cpp)
target_link_libraries(tile_cache_eviction_test PRIVATE aviation_host)
add_test(NAME tile_cache_eviction_test COMMAND tile_cache_eviction_test)

# Step 13 — TileFetchQueue contract test. Verifies the GL/worker
# bridge: enqueue dedupe, blocking claim, FIFO drain, generation
# invalidation, ready-queue overflow policy, and stop semantics.
add_executable(tile_fetch_queue_test tile_fetch_queue_test.cpp)
target_link_libraries(tile_fetch_queue_test PRIVATE aviation_host)
add_test(NAME tile_fetch_queue_test COMMAND tile_fetch_queue_test)

# Step 8 / Task 5 — visible-tile picker test for TileRenderer.
add_executable(visible_tile_picker_test visible_tile_picker_test.cpp)
target_link_libraries(visible_tile_picker_test PRIVATE aviation_host)
add_test(NAME visible_tile_picker_test COMMAND visible_tile_picker_test)

# Verify that adjacent tiles share common edges in clip space
# (i.e. tile boundaries are perfectly aligned, no visible seams).
add_executable(tile_alignment_test tile_alignment_test.cpp)
target_link_libraries(tile_alignment_test PRIVATE aviation_host)
add_test(NAME tile_alignment_test COMMAND tile_alignment_test)

# Step 9 / Task 2 — AirspaceStore smoke test (synthetic bboxes).
add_executable(airspace_bbox_test airspace_bbox_test.cpp)
target_link_libraries(airspace_bbox_test PRIVATE aviation_host)
add_test(NAME airspace_bbox_test COMMAND airspace_bbox_test)

# Step 9 / Task 2 — AirspaceStore real overlap test (OpenAIR snippet).
add_executable(airspace_overlap_test airspace_overlap_test.cpp)
target_link_libraries(airspace_overlap_test PRIVATE aviation_host)
add_test(NAME airspace_overlap_test COMMAND airspace_overlap_test)

# Step 9 / Task 2 review fix — synthetic Quadtree spatial-filter test
# (proves the Quadtree subdivides; uses 5 spread-out bboxes and tight
# regional queries that return fewer than the total).
add_executable(airspace_quadtree_filter_test airspace_quadtree_filter_test.cpp)
target_link_libraries(airspace_quadtree_filter_test PRIVATE aviation_host)
add_test(NAME airspace_quadtree_filter_test COMMAND airspace_quadtree_filter_test)

# Step 9 / Task 3 — pure color-mapping test for AirspaceRenderer
# (no GL, no Engine, no real OpenAIR).
add_executable(airspace_color_test airspace_color_test.cpp)
target_link_libraries(airspace_color_test PRIVATE aviation_host)
add_test(NAME airspace_color_test COMMAND airspace_color_test)

# Step 9 / Task 4 — visibleBbox() bounds check for Camera.
add_executable(camera_visible_bbox_test camera_visible_bbox_test.cpp)
target_link_libraries(camera_visible_bbox_test PRIVATE aviation_host)
add_test(NAME camera_visible_bbox_test COMMAND camera_visible_bbox_test)

# Camera::applyPixelScroll: pixel-to-deg conversion for touch pans,
# including the Mercator cos(lat) factor that prevents Y-axis drift
# of the ownship icon as the camera moves.
add_executable(camera_apply_pixel_scroll_test
               camera_apply_pixel_scroll_test.cpp)
target_link_libraries(camera_apply_pixel_scroll_test PRIVATE aviation_host)
add_test(NAME camera_apply_pixel_scroll_test
         COMMAND camera_apply_pixel_scroll_test)

# End-to-end Y-drift verification: simulates per-frame panning and
# checks that the icon's screen Y doesn't drift when the user pans
# horizontally (the exact user-reported failure mode).
add_executable(camera_y_drift_e2e_test camera_y_drift_e2e_test.cpp)
target_link_libraries(camera_y_drift_e2e_test PRIVATE aviation_host)
add_test(NAME camera_y_drift_e2e_test COMMAND camera_y_drift_e2e_test)

# Icon-vs-tile projection agreement. The icon (Camera::worldToScreen)
# and the tiles (Camera::worldToClip + viewport transform) MUST land
# at the same screen pixel for the same world point on non-square
# viewports. Catches the bug where the icon used scale*width/4 for
# BOTH X and Y px-per-world-unit but the tiles use scale*height/4
# for Y.
add_executable(camera_icon_tile_agreement_test
               camera_icon_tile_agreement_test.cpp)
target_link_libraries(camera_icon_tile_agreement_test PRIVATE aviation_host)
add_test(NAME camera_icon_tile_agreement_test
         COMMAND camera_icon_tile_agreement_test)

# Step 10 / Task 2 — ObstacleStore bbox query test (5 synthetic obstacles).
add_executable(obstacle_bbox_test obstacle_bbox_test.cpp)
target_link_libraries(obstacle_bbox_test PRIVATE aviation_host)
add_test(NAME obstacle_bbox_test COMMAND obstacle_bbox_test)

# Step 10 / Task 2 — substring type->color mapping test.
add_executable(obstacle_color_test obstacle_color_test.cpp)
target_link_libraries(obstacle_color_test PRIVATE aviation_host)
add_test(NAME obstacle_color_test COMMAND obstacle_color_test)

# Step 10 / Task 3 — pure-logic half of ObstacleLabelAtlas (glyphIndex,
# constants, isReady); GL upload is exercised on-device in Task 4.
add_executable(obstacle_label_atlas_test obstacle_label_atlas_test.cpp)
target_link_libraries(obstacle_label_atlas_test PRIVATE aviation_host)
add_test(NAME obstacle_label_atlas_test COMMAND obstacle_label_atlas_test)

# Step 12 / Task 1 — OwnshipStore round-trip + concurrent-writer test.
add_executable(ownship_store_test ownship_store_test.cpp)
target_link_libraries(ownship_store_test PRIVATE aviation_host)
add_test(NAME ownship_store_test COMMAND ownship_store_test)

# Step 12 (resumed) — OwnshipRenderer host-buildable test. Verifies
# the 4-vert textured-quad VBO contents + drawFrame edge cases
# (off-screen, invalid, no store, no atlas, atlas with no data).
# The GL draw path is exercised on-device.
add_executable(ownship_renderer_draw_diamond_test
               ownship_renderer_draw_diamond_test.cpp)
target_link_libraries(ownship_renderer_draw_diamond_test PRIVATE aviation_host)
add_test(NAME ownship_renderer_draw_diamond_test
         COMMAND ownship_renderer_draw_diamond_test)

# Step 12 (resumed) — OwnshipIconAtlas loader tests. Pure-logic;
# the GL body is compiled out on host.
add_executable(ownship_icon_atlas_test ownship_icon_atlas_test.cpp)
target_link_libraries(ownship_icon_atlas_test PRIVATE aviation_host)
add_test(NAME ownship_icon_atlas_test COMMAND ownship_icon_atlas_test)

# Step 12 (resumed) — smoke test that the real ownship_icon.png
# asset decodes + populates the OwnshipIconAtlas data path.
# argv[1] = path to the real PNG. Mirrors the obstacle / navaid
# real-asset test pattern (no add_test()).
add_executable(ownship_icon_real_asset_test ownship_icon_real_asset_test.cpp)
target_link_libraries(ownship_icon_real_asset_test PRIVATE
    aviation_host
    png_decoder_host_libs
    ${ZLIB_LIB}
)

# Step 12 / Task 2 — OwnshipTracker smooth-follow + framerate-independence.
add_executable(ownship_tracker_smooth_follow_test ownship_tracker_smooth_follow_test.cpp)
target_link_libraries(ownship_tracker_smooth_follow_test PRIVATE aviation_host)
add_test(NAME ownship_tracker_smooth_follow_test COMMAND ownship_tracker_smooth_follow_test)

# Step 12 / Task 2 — OwnshipTracker off-screen recenter + invalid ownship no-op.
add_executable(ownship_tracker_recenter_test ownship_tracker_recenter_test.cpp)
target_link_libraries(ownship_tracker_recenter_test PRIVATE aviation_host)
add_test(NAME ownship_tracker_recenter_test COMMAND ownship_tracker_recenter_test)

# Step 12 / Task 10 — Haversine + ETA math verification (mirrors the
# Java LocationProvider's computeEtaBearing + formatEta). Pure math,
# no GL, no Engine, no ownship store.
add_executable(eta_bearing_test eta_bearing_test.cpp)
target_link_libraries(eta_bearing_test PRIVATE aviation_host)
add_test(NAME eta_bearing_test COMMAND eta_bearing_test)

# Step 8 review / "strips at wrong latitudes" bug — verify the
# TileProvider builds OSM URLs with Slippy Map y (top-down) and not
# MBTiles y (bottom-up). The picker emits MBTiles y; OSM uses slippy
# y. Without the flip, the network fetches tiles for the opposite
# hemisphere whenever a tile is missing from offline + session cache.
add_executable(tile_provider_url_flip_test tile_provider_url_flip_test.cpp)
target_link_libraries(tile_provider_url_flip_test PRIVATE aviation_host)
add_test(NAME tile_provider_url_flip_test COMMAND tile_provider_url_flip_test)

# Smoke test that the real ZA-obstacles.csv asset parses + Quadtree-indexes.
# Pass the asset path as a command-line argument (the test runner doesn't
# know the asset location).
add_executable(obstacle_real_asset_parse_test obstacle_real_asset_parse_test.cpp)
target_link_libraries(obstacle_real_asset_parse_test PRIVATE aviation_host)

# Phase 2 — AerodromeStore parse + Quadtree-index + nearestInRadius
# (CSV-driven, no GL, no Engine).
add_executable(aerodrome_store_test aerodrome_store_test.cpp)
target_link_libraries(aerodrome_store_test PRIVATE aviation_host)
add_test(NAME aerodrome_store_test COMMAND aerodrome_store_test)

# Phase 2 — tap-to-inspect screen-space pick (mirrors
# Engine::nearestAerodrome without the Engine). Verifies the
# Quadtree walk + re-projection picks the closest facility
# within a 40 px radius and misses outside it.
add_executable(aerodrome_nearest_test aerodrome_nearest_test.cpp)
target_link_libraries(aerodrome_nearest_test PRIVATE aviation_host)
add_test(NAME aerodrome_nearest_test COMMAND aerodrome_nearest_test)

# Phase 2 (VFR chart styling) — outlined-glyph rasterizer. Verifies
# the new Glyph5x7::rasterizeAllOutlined helper paints fg on the
# original on-pixels and outline on the 1-px dilation, leaving
# far-off pixels transparent.
add_executable(aerodrome_label_outline_test aerodrome_label_outline_test.cpp)
target_link_libraries(aerodrome_label_outline_test PRIVATE aviation_host)
add_test(NAME aerodrome_label_outline_test COMMAND aerodrome_label_outline_test)

# Phase 2 (VFR chart styling) — packGlyphForShader bit-reversal
# lock-in was removed in Phase 2 follow-up. The SDF atlas is baked
# in the correct orientation by app/scripts/sdf_atlas_gen.py and
# the C++ side reads it without bit-twiddling. The new lock-in
# test (sdf_atlas_loader_test, below) covers the pre-baked atlas
# instead.

# Phase 2 follow-up — SdfAtlas5x7 loader test. Verifies the CPU-side
# validation (size check, glyph-to-cell UV math, "isReady" without
# GL), and pins the orientation of the pre-baked atlas (cell (0,0)
# is glyph '0' with the top arc facing up — the same orientation the
# device's AerodromeRenderer label path will sample).
add_executable(sdf_atlas_loader_test sdf_atlas_loader_test.cpp)
target_link_libraries(sdf_atlas_loader_test PRIVATE aviation_host)
add_test(NAME sdf_atlas_loader_test COMMAND sdf_atlas_loader_test)

# Phase E — NavaidStore parse + Quadtree-index + nearestInRadius
# (CSV-driven, no GL, no Engine). Mirrors aerodrome_store_test.
add_executable(navaid_store_test navaid_store_test.cpp)
target_link_libraries(navaid_store_test PRIVATE aviation_host)
add_test(NAME navaid_store_test COMMAND navaid_store_test)

# Phase E — NavaidParser edge cases (empty, missing cols, bad lat/lon).
add_executable(navaid_parser_test navaid_parser_test.cpp)
target_link_libraries(navaid_parser_test PRIVATE aviation_host)
add_test(NAME navaid_parser_test COMMAND navaid_parser_test)

# Phase E — real ZA-navaids.csv asset smoke test. Asserts known VOR /
# VOR-DME / NDB are present and the Quadtree query returns the right
# ids in a tight bbox around JNB.
add_executable(navaid_real_asset_test navaid_real_asset_test.cpp)
target_link_libraries(navaid_real_asset_test PRIVATE aviation_host)
add_test(NAME navaid_real_asset_test COMMAND navaid_real_asset_test)
