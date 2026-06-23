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
project(aviation_engine_host_tests CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Source list — intentionally excludes native-lib.cpp, sqlite3.c, and
# all storage/ files (those are exercised by the Android build).
set(HOST_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/Tessellator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/WebMercator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/OpenAirParser.cpp"
)

add_library(aviation_host STATIC ${HOST_SOURCES})

target_include_directories(aviation_host PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser"
    # app/src/test/cpp -> app/src/test -> app/src -> app -> repo root
    # -> third_party/earcut/include
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/earcut/include"
)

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
