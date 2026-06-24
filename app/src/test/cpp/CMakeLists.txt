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
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/WebMercator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/Camera.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/OpenAirParser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/terrain/HgtParser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/terrain/ElevationProvider.cpp"
)

add_library(aviation_host STATIC ${HOST_SOURCES})

target_include_directories(aviation_host PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/core"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/terrain"
    # app/src/test/cpp -> app/src/test -> app/src -> app -> repo root
    # -> third_party/earcut/include
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/earcut/include"
)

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

add_executable(hgt_parser_test hgt_parser_test.cpp)
target_link_libraries(hgt_parser_test PRIVATE aviation_host)
add_test(NAME hgt_parser_test COMMAND hgt_parser_test)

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
