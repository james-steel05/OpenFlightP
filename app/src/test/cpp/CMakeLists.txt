cmake_minimum_required(VERSION 3.22.1)
project(aviation_engine_host_tests CXX)

# Host-side test harness. Build with:
#   cmake -S app/src/test/cpp -B app/src/test/cpp/build -G "Unix Makefiles"
#   cmake --build app/src/test/cpp/build
#   ctest --test-dir app/src/test/cpp/build --output-on-failure
#
# NOTE: As of M2 this harness is scaffolded but unused — the WSL
# environment for this project does not ship a C++ toolchain (no g++,
# no cmake, no apt). The authoritative verification path is the NDK
# build (`./gradlew assembleDebug`). When a host toolchain is
# available, uncomment the blocks below.

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)

# ---- storage sources (the NDK target also compiles these) ----
# add_library(aviation_storage_host STATIC
#         ../../main/cpp/storage/SqliteDb.cpp
#         ../../main/cpp/storage/OfflineStore.cpp
#         ../../main/cpp/storage/SessionCache.cpp
# )
# target_include_directories(aviation_storage_host PUBLIC ../../main/cpp)
#
# add_library(sqlite_host STATIC
#         ../../../../third_party/sqlite/sqlite3.c
# )
# target_include_directories(sqlite_host PUBLIC ../../../../third_party/sqlite)
# target_link_libraries(aviation_storage_host PUBLIC sqlite_host)
#
# enable_testing()
# add_executable(test_offline_store test_offline_store.cpp)
# target_link_libraries(test_offline_store PRIVATE aviation_storage_host)
# add_test(NAME test_offline_store COMMAND test_offline_store)
#
# add_executable(test_session_cache test_session_cache.cpp)
# target_link_libraries(test_session_cache PRIVATE aviation_storage_host)
# add_test(NAME test_session_cache COMMAND test_session_cache)
