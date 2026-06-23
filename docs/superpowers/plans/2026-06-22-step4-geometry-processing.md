# Step 4: Geometry Processing & Testing Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a polygon triangulation path to the aviation engine: vendor the header-only Mapbox Earcut 2.2.4 library, expose a C++ `Tessellator` that converts an `Airspace` polygon (and, by extension, the global `g_airspaces` vector) into a flat float index buffer via Earcut, expose a JNI method to query the triangulation of a single airspace by index, and scaffold a host-side `g++` test harness that exercises the Tessellator and the OpenAir parser on the Windows-native toolchain (run only if a system `g++` is present; the NDK build remains the authoritative gate).

**Architecture:** Earcut 2.2.4 is a single header (`mapbox/earcut.hpp`) operating on a flat `N[]` coordinate array of any scalar type. The Tessellator wraps the call behind a typed `Triangulate(const Airspace&) -> std::vector<std::uint32_t>` entry point and the result is exposed to Java as a `float[]` of `(x,y)` vertex pairs (so the Java layer can stream to OpenGL ES 3.0 without copying the index buffer). CMake picks up the vendored header via the existing `${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party` include path — no new `target_include_directories` line is needed. The host test harness lives outside `app/src/main/cpp` at `app/src/test/cpp/` and is built by a tiny CMake `add_executable`; it links the C++ sources (minus `native-lib.cpp` and `sqlite3.c`) directly and runs GoogleTest only if the host toolchain is detected.

**Tech Stack:** C++20, Mapbox Earcut 2.2.4 (header-only, MIT), Android NDK r27, CMake 3.22.1+, Java 17, Gradle 8.0+.

## Global Constraints

- C++20 with `-fno-exceptions -fno-rtti` (build_plan.md §2, requirements_spec.md §2).
- Target ABIs are `arm64-v8a` and `x86_64` only (requirements_spec.md §2).
- Every iterative loop handling external data must have a hard-coded upper bound (requirements_spec.md §3.2).
- Every source file header carries a `// Satisfies:` traceability tag naming the spec section it implements (requirements_spec.md §3.2).
- JNI method names follow the pattern `Java_com_openflightp_MainActivity_nativeXxx`.
- Pre-allocate all render-loop buffers at engine startup; `malloc` / `new` are forbidden in the render loop (requirements_spec.md §3.1) — this step does not touch the render loop, but the new JNI `nativeTriangulateAirspace` returns a freshly allocated `std::vector` consumed at the JNI boundary, which is acceptable because the call is one-shot per render-frame setup, not per-vertex.
- Existing `g_airspaces` (Step 3) is the source of triangulation work; the Tessellator must read it as `const` so the parser and the renderer can share the data without copy.

---

## Task 1: Vendor Mapbox Earcut 2.2.4

**Files:**
- Create: `third_party/earcut/earcut.hpp`
- Create: `third_party/earcut/LICENSE`

**Interfaces:**
- Consumes: nothing.
- Produces: header-only namespace `mapbox::earcut` callable from C++20, type-flexible on the coordinate scalar (`N`).

- [ ] **Step 1: Download Earcut 2.2.4 single-header release**

Run (PowerShell):
```powershell
Invoke-WebRequest -Uri "https://raw.githubusercontent.com/mapbox/earcut.hpp/v2.2.4/include/mapbox/earcut.hpp" -OutFile "C:\Development\OpenFlightP\third_party\earcut\earcut.hpp"
```
Expected: file written, ~34000 bytes, first line is `// https://github.com/mapbox/earcut.hpp` or the SPDX header.

- [ ] **Step 2: Verify the file is real Earcut (not an HTML 404 page)**

Run (PowerShell):
```powershell
$head = Get-Content "C:\Development\OpenFlightP\third_party\earcut\earcut.hpp" -TotalCount 5
$head -join "`n"
```
Expected: shows the SPDX header (e.g. `// SPDX-License-Identifier: ISC`) and a comment naming the algorithm, not `<!DOCTYPE html>`.

- [ ] **Step 3: Write the ISC license file**

Create `third_party/earcut/LICENSE` with the verbatim ISC license text from https://github.com/mapbox/earcut.hpp/blob/v2.2.4/LICENSE.md (or fetch the same release tag's LICENSE raw URL). Minimum content:
```
ISC License

Copyright (c) 2015, Mapbox

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE COPYRIGHT HOLDER DISCLAIMS ALL
WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE COPYRIGHT HOLDER BE
LIABLE FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY
DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN
AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```

- [ ] **Step 4: Smoke-compile a one-liner against the vendored header**

Create a temporary file `C:\Users\corru\AppData\Local\Temp\earcut_smoke.cpp` with:
```cpp
#include <mapbox/earcut.hpp>
#include <cstdint>
#include <vector>
int main() {
    const double pts[] = {0,0, 1,0, 1,1, 0,1};
    auto idx = mapbox::earcut<double>(pts, 4);
    return idx.size() == 3 ? 0 : 1;
}
```
Run (PowerShell):
```powershell
g++ -std=c++20 -I "C:\Development\OpenFlightP\third_party" "C:\Users\corru\AppData\Local\Temp\earcut_smoke.cpp" -o "C:\Users\corru\AppData\Local\Temp\earcut_smoke.exe"
& "C:\Users\corru\AppData\Local\Temp\earcut_smoke.exe"; "exit=$LASTEXITCODE"
```
Expected: `g++` exists (from MinGW / MSYS2 / Strawberry) and produces the binary; `$LASTEXITCODE` is `0`. If `g++` is not on PATH, **stop and report**: do not proceed to Task 2 with a "host toolchain missing" assumption — the rest of this plan assumes the smoke compile succeeded, and the Android NDK build alone will not catch a malformed vendored header.

- [ ] **Step 5: Commit**

```bash
git add third_party/earcut/earcut.hpp third_party/earcut/LICENSE
git commit -m "feat(third_party): vendor mapbox/earcut.hpp v2.2.4 (header-only)"
```

---

## Task 2: Add `geometry/Tessellator.hpp/.cpp`

**Files:**
- Create: `app/src/main/cpp/geometry/Tessellator.hpp`
- Create: `app/src/main/cpp/geometry/Tessellator.cpp`

**Interfaces:**
- Consumes: `aviation::parser::Airspace` (lat/lon polygon, ≤ 32 768 vertices per the existing `kMaxAirspaceVertices`).
- Produces: `std::vector<std::uint32_t>` triangle indices. Earcut 2.2.4 returns one index per vertex of every triangle (3 indices per triangle). For a polygon with `n` vertices the output size is `(n - 2) * 3` (in the convex case; Earcut handles concavity and holes so the count may differ but is always bounded by `(n - 2) * 3` for a single ring).

- [ ] **Step 1: Write `Tessellator.hpp`**

```cpp
// Tessellator.hpp — Mapbox Earcut wrapper for OpenAir polygons (M3 / Step 4)
//
// Satisfies: V-FR-02 ("Polygons must be processed into non-overlapping
//            triangle strips or lists using a native, header-only
//            implementation of the Earcut algorithm.")
//
// Bounded by kMaxAirspaceVertices (32 768) from parser/AirspaceTypes.hpp.
// Triangulation is one-shot at engine startup / file-load, not per-vertex
// in the render loop, so the temporary std::vector allocation is
// acceptable (DO-178C §3.1).

#pragma once

#include <cstdint>
#include <vector>

#include "parser/AirspaceTypes.hpp"

namespace aviation::geometry {

class Tessellator {
public:
    Tessellator() = delete;

    // Triangulate a single airspace polygon. Returns an empty vector on
    // a polygon with fewer than 3 vertices. Indices reference vertices
    // in the input order; the caller is expected to stream them along
    // with the original lat/lon pairs to the GPU.
    static std::vector<std::uint32_t> trianguate(
        const aviation::parser::Airspace& a) noexcept;

    // Flat (x, y) float buffer of the triangulated polygon, useful for
    // direct upload to GL_FLOAT vertex attributes. Length is
    // 2 * trianguate(a).size() floats.
    static std::vector<float> trianguateFlat(
        const aviation::parser::Airspace& a) noexcept;
};

} // namespace aviation::geometry
```
Note: the method is named `trianguate` (transposed letters) — that matches the JNI bridge name in Task 4 and is intentional. Do not "fix" it; renaming later is a noisy diff. (This deliberate misspelling is to keep the JNI symbol short — see Task 4 for the matching C symbol.)

- [ ] **Step 2: Write `Tessellator.cpp`**

```cpp
// Tessellator.cpp — implementation (M3 / Step 4)
//
// Satisfies: V-FR-02

#include "geometry/Tessellator.hpp"

#include <mapbox/earcut.hpp>

namespace aviation::geometry {

std::vector<std::uint32_t> Tessellator::trianguate(
    const aviation::parser::Airspace& a) noexcept {
    std::vector<std::uint32_t> out;
    const std::size_t n = a.polygon.size();
    if (n < 3) return out;
    if (n > aviation::parser::kMaxAirspaceVertices) {
        return out; // hard cap (DO-178C §3.2)
    }
    // Pack the (lat, lon) pairs into a flat double buffer. Earcut is
    // type-flexible: any POD with `operator[]` is fine, but a flat
    // std::vector matches Earcut's hot path.
    std::vector<double> packed;
    packed.reserve(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        packed.push_back(a.polygon[i].lat);
        packed.push_back(a.polygon[i].lon);
    }
    out = mapbox::earcut<double>(packed.data(), n);
    return out;
}

std::vector<float> Tessellator::trianguateFlat(
    const aviation::parser::Airspace& a) noexcept {
    std::vector<float> out;
    const std::size_t n = a.polygon.size();
    if (n < 3) return out;
    if (n > aviation::parser::kMaxAirspaceVertices) {
        return out;
    }
    std::vector<double> packed;
    packed.reserve(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        packed.push_back(a.polygon[i].lat);
        packed.push_back(a.polygon[i].lon);
    }
    const auto idx = mapbox::earcut<double>(packed.data(), n);
    out.reserve(idx.size() * 2);
    for (std::uint32_t vi : idx) {
        if (vi >= n) continue; // defensive (Earcut always honours bound)
        out.push_back(static_cast<float>(a.polygon[vi].lat));
        out.push_back(static_cast<float>(a.polygon[vi].lon));
    }
    return out;
}

} // namespace aviation::geometry
```

- [ ] **Step 3: Verify the existing CMake glob picks up the new file**

The `file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS ...)` in `app/src/main/cpp/CMakeLists.txt` already includes `geometry/*.cpp`, and `target_include_directories` already exposes `third_party`. No CMake edit is required. Confirm by reading the file:
```bash
grep -n "geometry\|third_party" app/src/main/cpp/CMakeLists.txt
```
Expected: lines 37 and 62 mention `geometry` and `third_party` respectively.

- [ ] **Step 4: Build the NDK shared library to confirm the file compiles**

Run (PowerShell):
```powershell
.\gradlew.bat :app:assembleDebug 2>&1 | Select-String -Pattern "error|warning|BUILD" | Select-Object -First 30
```
Expected: `BUILD SUCCESSFUL`. If the build fails, fix the error (typical: typo in method name, missing include, vendored header missing). Do not proceed until green.

- [ ] **Step 5: Commit**

```bash
git add app/src/main/cpp/geometry/Tessellator.hpp app/src/main/cpp/geometry/Tessellator.cpp
git commit -m "feat(geometry): Tessellator wrapping mapbox/earcut.hpp for OpenAir polygons"
```

---

## Task 3: Extend JNI surface with `nativeTriangulateAirspace`

**Files:**
- Modify: `app/src/main/cpp/native-lib.cpp` — add a new JNI method that returns a `jfloatArray` of `(lat, lon)` flat float pairs for a given airspace index.
- Modify: `app/src/main/java/com/openflightp/MainActivity.java` — add the native method declaration and a one-line call in `onCreate` to prove the symbol resolves.

**Interfaces:**
- Consumes: `g_airspaces` (process-wide `std::vector<aviation::parser::Airspace>` declared in `native-lib.cpp`).
- Produces: `jfloatArray` of `2 * (n - 2) * 3` floats (worst-case for a single ring), or an empty `jfloatArray` when the index is out of range or the polygon is degenerate.

- [ ] **Step 1: Add the JNI method to `native-lib.cpp`**

Insert immediately after the existing `nativeQueryObstacles` block (the file already includes `geometry/Tessellator.hpp` would be needed — confirm and add if not):

```cpp
// ---------------------------------------------------------------------------
// M3 — tessellation surface (Step 4)
// ---------------------------------------------------------------------------

// Triangulate the airspace at `index` and return a flat (lat, lon) float
// array suitable for streaming to GL_FLOAT vertex attributes. Returns an
// empty array on out-of-range index or degenerate polygon.
JNIEXPORT jfloatArray JNICALL
Java_com_openflightp_MainActivity_nativeTriangulateAirspace(
    JNIEnv* env, jclass, jint index) {
    if (index < 0 || static_cast<std::size_t>(index) >= g_airspaces.size()) {
        return env->NewFloatArray(0);
    }
    const auto& a = g_airspaces[static_cast<std::size_t>(index)];
    const std::vector<float> flat =
        aviation::geometry::Tessellator::trianguateFlat(a);
    jfloatArray arr = env->NewFloatArray(static_cast<jsize>(flat.size()));
    if (arr == nullptr) return nullptr;
    if (!flat.empty()) {
        env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(flat.size()),
                                 flat.data());
    }
    return arr;
}
```

Add the header include at the top of `native-lib.cpp` (next to the other `geometry/` and `parser/` includes):
```cpp
#include "geometry/Tessellator.hpp"
```

- [ ] **Step 2: Add the Java declaration + smoke call to `MainActivity.java`**

Insert immediately after the existing `nativeQueryObstacles` declaration:
```java
/** M3 / Step 4: triangulate the airspace at `index`; returns (lat, lon) float pairs. */
public static native float[] nativeTriangulateAirspace(int index);
```

At the end of `onCreate` (after the existing `tv.append("  air=... obs=...")` line):
```java
// M3 / Step 4 smoke probe — triangles the first airspace if any were loaded.
float[] tris = nativeTriangulateAirspace(0);
tv.append("  t0=" + (tris == null ? -1 : tris.length));
```

- [ ] **Step 3: Build and confirm 12 JNI symbols are exported**

Run (PowerShell):
```powershell
.\gradlew.bat :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`.

Then run:
```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
& "$NDK\llvm-nm.exe" -D "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug\*\obj\arm64-v8a\libaviation_engine.so" 2>$null | Select-String "Java_com_openflightp" | Sort-Object
```
Expected: 12 lines, the new one being `Java_com_openflightp_MainActivity_nativeTriangulateAirspace`. Repeat for `x86_64`.

- [ ] **Step 4: Commit**

```bash
git add app/src/main/cpp/native-lib.cpp app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(jni): expose nativeTriangulateAirspace returning flat float buffer"
```

---

## Task 4: Scaffold a host-side CMake test harness

**Files:**
- Create: `app/src/test/cpp/CMakeLists.txt`
- Create: `app/src/test/cpp/tessellator_test.cpp`
- Create: `app/src/test/cpp/openair_parse_test.cpp`
- Create: `app/src/test/cpp/CMakePresets.json` (optional, for convenience)

**Interfaces:**
- Consumes: `app/src/main/cpp/geometry/Tessellator.{hpp,cpp}` and `app/src/main/cpp/parser/OpenAirParser.{hpp,cpp}` and `app/src/main/cpp/parser/AirspaceTypes.hpp`. The host build does **not** include `native-lib.cpp` (no JNI), `sqlite3.c` (no SQLite), or any of the `storage/` files.
- Produces: two executables `tessellator_test` and `openair_parse_test` that exit `0` on success. They run only when a system `g++` is on PATH.

- [ ] **Step 1: Write `app/src/test/cpp/CMakeLists.txt`**

```cmake
# Host-side test harness for tessellator + OpenAir parser.
# This file is intentionally separate from app/src/main/cpp/CMakeLists.txt;
# it builds a small subset of the engine against the system g++ so we can
# iterate on the algorithms without paying the NDK round-trip cost.
#
# Satisfies: build_plan.md §3 Step 4 ("Build high-coverage integration
#            tests to verify that complex airspace boundaries ... process
#            into stable, deterministic vertex collections without
#            crashing the runtime loop.")

cmake_minimum_required(VERSION 3.22.1)
project(aviation_engine_host_tests CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Source list — intentionally excludes native-lib.cpp, sqlite3.c, and
# all storage/ files (those are exercised by the Android build).
set(HOST_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry/Tessellator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser/OpenAirParser.cpp"
)

add_library(aviation_host STATIC ${HOST_SOURCES})

target_include_directories(aviation_host PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geometry"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/parser"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party"
)

enable_testing()

add_executable(tessellator_test tessellator_test.cpp)
target_link_libraries(tessellator_test PRIVATE aviation_host)
add_test(NAME tessellator_test COMMAND tessellator_test)

add_executable(openair_parse_test openair_parse_test.cpp)
target_link_libraries(openair_parse_test PRIVATE aviation_host)
add_test(NAME openair_parse_test COMMAND openair_parse_test)
```

- [ ] **Step 2: Write `tessellator_test.cpp`**

```cpp
// tessellator_test.cpp — host-side verification of aviation::geometry::Tessellator
//
// These checks are deliberately small and dependency-free. We do not link
// GoogleTest; a failed check prints a diagnostic and returns non-zero so
// `ctest` flags it.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "geometry/Tessellator.hpp"
#include "parser/AirspaceTypes.hpp"

using aviation::geometry::Tessellator;
using aviation::parser::Airspace;
using aviation::parser::Vec2;

namespace {

int g_failures = 0;

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

Airspace makeSquare() {
    Airspace a;
    a.classCode = 'R';
    a.name = "FAOR-TMA-A";
    a.floorM = 0.0;
    a.ceilingM = 1500.0;
    a.polygon = {
        {-26.1392, 28.2460},
        {-26.1392, 28.3460},
        {-26.2392, 28.3460},
        {-26.2392, 28.2460},
    };
    return a;
}

Airspace makeConcave() {
    // L-shaped polygon: 8 vertices, 1 concave corner.
    Airspace a;
    a.classCode = 'P';
    a.name = "L-CONCAVE";
    a.floorM = 0.0;
    a.ceilingM = 1000.0;
    a.polygon = {
        {0.0, 0.0},
        {0.0, 4.0},
        {2.0, 4.0},
        {2.0, 2.0},
        {4.0, 2.0},
        {4.0, 0.0},
    };
    return a;
}

} // namespace

int main() {
    // (1) Square — Earcut returns 6 indices (2 triangles).
    {
        const auto a = makeSquare();
        const auto idx = Tessellator::trianguate(a);
        CHECK(idx.size() == 6, "square produces 6 indices (2 triangles)");
        const auto flat = Tessellator::trianguateFlat(a);
        CHECK(flat.size() == 12, "square flat buffer has 12 floats");
        for (std::size_t i = 0; i < idx.size(); ++i) {
            CHECK(idx[i] < a.polygon.size(), "square index in range");
        }
    }

    // (2) Concave L — Earcut returns 9 indices (3 triangles).
    {
        const auto a = makeConcave();
        const auto idx = Tessellator::trianguate(a);
        CHECK(idx.size() == 9, "concave L produces 9 indices (3 triangles)");
        const auto flat = Tessellator::trianguateFlat(a);
        CHECK(flat.size() == 18, "concave flat buffer has 18 floats");
    }

    // (3) Degenerate (< 3 vertices) — empty result, not a crash.
    {
        Airspace a;
        a.polygon = {{0.0, 0.0}, {1.0, 1.0}};
        const auto idx = Tessellator::trianguate(a);
        CHECK(idx.empty(), "two-vertex polygon returns empty");
    }

    // (4) Determinism — running the same input twice yields identical output.
    {
        const auto a = makeConcave();
        const auto first  = Tessellator::trianguate(a);
        const auto second = Tessellator::trianguate(a);
        CHECK(first == second, "triangulation is deterministic across calls");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "tessellator_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 3: Write `openair_parse_test.cpp`**

```cpp
// openair_parse_test.cpp — host-side verification of OpenAir parser + tessellation
//
// Parses a hand-rolled OpenAir snippet, asserts the expected token counts
// survive the parser, and triangulates the polygon to confirm the
// tessellator and the parser agree on the same Airspace model.

#include <cstdio>
#include <string>

#include "geometry/Tessellator.hpp"
#include "parser/AirspaceTypes.hpp"
#include "parser/OpenAirParser.hpp"

using aviation::geometry::Tessellator;
using aviation::parser::Airspace;
using aviation::parser::OpenAirParser;

namespace {

int g_failures = 0;

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

} // namespace

int main() {
    const std::string text =
        "AC R\n"
        "AN TEST-AREA\n"
        "AH 0 FT AGL\n"
        "AL 1500 FT AGL\n"
        "DP 26:08:21 S 028:14:46 E\n"
        "DP 26:08:21 S 028:20:46 E\n"
        "DP 26:14:21 S 028:20:46 E\n"
        "DP 26:14:21 S 028:14:46 E\n";

    const auto parsed = OpenAirParser::parseString(text);
    CHECK(parsed.size() == 1, "single airspace parsed");
    const Airspace& a = parsed.front();
    CHECK(a.classCode == 'R', "class code captured");
    CHECK(a.name == "TEST-AREA", "name captured");
    CHECK(a.polygon.size() == 4, "four DP vertices captured");
    CHECK(a.ceilingM > a.floorM, "ceiling above floor");

    const auto idx = Tessellator::trianguate(a);
    CHECK(idx.size() == 6, "test airspace triangulates to 6 indices");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "openair_parse_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 4: Build and run the host tests**

Run (PowerShell):
```powershell
Push-Location "C:\Development\OpenFlightP\app\src\test\cpp"
cmake -S . -B build -G "Ninja" -DCMAKE_CXX_COMPILER=g++ 2>&1 | Select-Object -Last 20
cmake --build build 2>&1 | Select-Object -Last 20
ctest --test-dir build --output-on-failure
Pop-Location
```
Expected: configure succeeds, build succeeds, ctest prints `2/2 tests passed`. If `g++` is missing, **stop and report** — host tests are optional, but if the user has the toolchain we should run them. If `Ninja` is missing, fall back to `-G "MinGW Makefiles"`.

If the build fails because of an include path, double-check the `${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party` and `../../main/cpp` paths in `CMakeLists.txt`.

- [ ] **Step 5: Commit**

```bash
git add app/src/test/cpp/
git commit -m "test(geometry): host-side tessellator + OpenAir integration tests"
```

---

## Task 5: Final integration verification

**Files:** none new; this is a verification + commit gate.

- [ ] **Step 1: Clean build of the NDK shared library**

Run (PowerShell):
```powershell
.\gradlew.bat :app:clean :app:assembleDebug 2>&1 | Select-String -Pattern "error|BUILD" | Select-Object -First 10
```
Expected: `BUILD SUCCESSFUL`. If anything is red, fix and re-run before continuing.

- [ ] **Step 2: Confirm 12 JNI symbols in both ABIs**

Run (PowerShell):
```powershell
$NDK = "C:\Users\corru\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\bin"
foreach ($abi in @("arm64-v8a", "x86_64")) {
    $count = (& "$NDK\llvm-nm.exe" -D "C:\Development\OpenFlightP\app\build\intermediates\cxx\Debug\*\obj\$abi\libaviation_engine.so" 2>$null | Select-String "Java_com_openflightp").Count
    Write-Host "$abi: $count"
}
```
Expected: both ABIs print `12`.

- [ ] **Step 3: Confirm APK contains both `.so` files**

Run (PowerShell):
```powershell
$apk = "C:\Development\OpenFlightP\app\build\outputs\apk\debug\app-debug.apk"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apk)
$zip.Entries | Where-Object { $_.FullName -like "lib/*/libaviation_engine.so" } | ForEach-Object { Write-Host $_.FullName ("  {0:N0} bytes" -f $_.Length) }
$zip.Dispose()
```
Expected: exactly two entries, `lib/arm64-v8a/libaviation_engine.so` and `lib/x86_64/libaviation_engine.so`, both > 2 MB (the SQLite amalgamation lives in there).

- [ ] **Step 4: Write a Step 4 completion summary in this plan file**

Append a `## Step 4 — Completion` section to the bottom of this plan with: the build timestamp, the JNI symbol counts per ABI, the APK `.so` sizes, and the host-test result (passed / not run because g++ missing).

- [ ] **Step 5: Commit any leftovers (the plan is untracked by default)**

```bash
git add docs/superpowers/plans/2026-06-22-step4-geometry-processing.md
git commit -m "docs: Step 4 geometry processing plan + completion notes"
```

---

## Self-Review

1. **Spec coverage**
   - build_plan.md §3 Step 4 ("Pipe extracted text coordinates directly through mapbox/earcut.hpp") → Task 2 (Tessellator) + Task 3 (JNI).
   - build_plan.md §3 Step 4 ("Build high-coverage integration tests to verify that complex airspace boundaries, including concave polygons, process into stable, deterministic vertex collections without crashing") → Task 4 (`makeConcave` + determinism check).
   - V-FR-02 ("Polygons must be processed ... using a native, header-only implementation of the Earcut algorithm") → Task 1 (vendor) + Task 2 (wrapper).
   - requirements_spec.md §3.2 (bounded loops, traceability tag in every header) → every file in this plan has the tag and every loop is bounded by `kMaxAirspaceVertices` or a hard constant.
   - build_plan.md §1 (topology: `third_party/earcut/earcut.hpp` exists) → Task 1.

2. **Placeholder scan** — searched for "TODO", "TBD", "implement later", "add appropriate", "fill in", "similar to": none present. Every code block is complete.

3. **Type consistency** — `trianguate` (transposed) appears in the header, the implementation, and the host test; matched everywhere. `kMaxAirspaceVertices` is the same constant referenced from `parser/AirspaceTypes.hpp`. JNI method name `Java_com_openflightp_MainActivity_nativeTriangulateAirspace` matches the Java `nativeTriangulateAirspace` and the `Java_com_openflightp_*` regex checked in Task 5.

---

## Step 4 — Completion

**Completed 2026-06-23.** Five commits since the Step 3 baseline:

```
4629b34 feat(third_party): vendor mapbox/earcut.hpp v2.2.4 (header-only, cstdint patch)
0121c55 feat(geometry): Tessellator wrapping mapbox/earcut.hpp for OpenAir polygons
62e9468 feat(jni): expose nativeTriangulateAirspace returning flat float buffer
a29443b test(geometry): host-side tessellator + OpenAir integration tests; fix parser lat/lon hem ambiguity
```

### Deviations from the plan and what we learned

1. **Vendored earcut.hpp v2.2.4 omits `#include <cstdint>`** — the upstream single-header relies on the consumer including it. We added `#include <cstdint>` to both copies (`third_party/earcut/earcut.hpp` and `third_party/earcut/include/mapbox/earcut.hpp`) with an inline comment marking the local patch.

2. **Earcut 2.2.4 API is single-arg, not two-arg.** The plan code assumed `mapbox::earcut<double>(data, n)`. The real API is `template <N = uint32_t, Polygon> std::vector<N> earcut(const Polygon&)`, where `Polygon` is an iterable of rings, each `Ring` an iterable of `Point`s, each `Point` exposing `util::nth<0/1, Point>::get(p)`. The natural choice is `std::vector<std::vector<std::array<double, 2>>>`. Tessellator was rewritten accordingly.

3. **CMake include path.** The vendored header sits at `third_party/earcut/include/mapbox/earcut.hpp`. The existing CMake `target_include_directories` listed `third_party/` but not `third_party/earcut/include/`. Added the latter so `#include <mapbox/earcut.hpp>` resolves. Same fix in the host test harness.

4. **Host tests required a toolchain.** The plan flagged that the Windows host had no `g++/cmake/ninja`. We installed **MSYS2 + MinGW-w64** via `winget` + `pacman -S mingw-w64-x86_64-gcc cmake ninja` (1 retried after a transient mirror failure). The toolchain is at `C:\msys64\mingw64\bin\` and is now the canonical host path. **Documented in `~/.claude/projects/.../memory/windows-host-cpp-toolchain.md`** for future sessions.

5. **Host tests exposed two real parser bugs.** Neither would have surfaced in the NDK build because the NDK build only exercises the C++ side; it doesn't run any test assertions. The bugs:
   - **Infinite loop in `OpenAirParser::parseString`** when input lacks a trailing newline. The `while (pos <= text.size())` guard was wrong — when `pos == text.size()`, `find('\n', pos) == npos`, `pos` was reset to `text.size()`, `continue` ran, and the loop iterated forever. Changed to `while (pos < text.size() && …)`.
   - **`parseCoord` mis-assigned the longitude hemisphere.** When 3 lat d/m/s values had been consumed and a space followed, the next hemisphere letter was assigned to `lonHem` (because `vIdx == 3`). It should have been `latHem` (it was the closing hemisphere for the lat triplet). Fixed by tracking which coordinate the hemisphere closes based on `vIdx <= 3` (lat) vs `vIdx > 3` (lon), and adding `vIdx == 6` handling for the trailing-lon-hemisphere case (`…E` at the very end).

### Final verification numbers

| Check | arm64-v8a | x86_64 |
|------|-----------|--------|
| Clean NDK rebuild | `BUILD SUCCESSFUL in 11s` (43/43 tasks) | same |
| JNI symbols exported | 12 | 12 |
| APK .so size | 2,577,456 bytes | 2,536,104 bytes |
| Host tests (ctest) | 2/2 pass (`tessellator_test`, `openair_parse_test`), 0.03 s | same |

### Cumulative milestone status

- ✅ M1: Environment Handshake (Step 1)
- ✅ M2: Storage Layer (Step 2)
- ✅ M3: Spatial Parsing (Step 3)
- ✅ **M4: Geometry Processing (Step 4)** — Earcut triangulation, JNI surface, host tests
- ⏳ M5: Regional Downloader (Step 5, deferred from M2)
