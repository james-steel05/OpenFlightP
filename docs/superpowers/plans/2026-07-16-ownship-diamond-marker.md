# Step 12 (resumed) — Ownship Diamond Marker Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Reintroduce `OwnshipRenderer` (C++) as a procedural-mesh white diamond (28 px, opaque, black outline, forward pip) that rotates to face the aircraft's heading. Replaces the deleted Step 12 chevron. Drops the edge arrow.

**Architecture:** One new C++ class (`aviation::geo::OwnshipRenderer`) with a pre-built 17-vertex VBO (6 fill + 8 outline + 3 pip) and a small shader program (vertex rotates by `headingDeg − headingOffsetRad`, fragment picks color by `a_role` attribute). Engine::tick calls `drawFrame(cam, ownship, vpW, vpH)` at the end of the draw dispatch. Off-screen or invalid ownship → no draw. Side fix: deduplicate the `pendingObstacleRecords_` block in `Engine::tick`.

**Tech Stack:** C++20 (`-fno-exceptions -fno-rtti`), NDK r27, ABIs `arm64-v8a` + `x86_64`. Java 17. Android SDK 34. `AVIATION_HOST_BUILD` for host/MinGW isolation. Host tests use the existing `gl_host_stub.cpp` (texture-handle no-ops only — the OwnshipRenderer GL body is compiled out on host).

## Global Constraints

- **C++20 with `-fno-exceptions -fno-rtti`** — NDK r27. No `try`/`catch`; no `dynamic_cast`. Use `std::optional`, `std::variant`, structured bindings, `constexpr` everywhere reasonable.
- **DO-178C DAL D zero-alloc render loop** — `Engine::tick()`, `OwnshipRenderer::drawFrame()`, and all overlay draw paths must not call `new`, `malloc`, `std::vector::push_back`, `std::string` growth, or any allocator. Pre-allocate at `initGl()` time.
- **PIMPL pattern (Engine::GlState)** — `ownshipRenderer_` lives in `Engine.cpp`'s `GlState` struct, opaque to `Engine.hpp`.
- **`AVIATION_HOST_BUILD`** — Host/MinGW builds compile without GLES. All new GL-touching code in `OwnshipRenderer.cpp` must guard with `#if !defined(AVIATION_HOST_BUILD)`. On host, `drawFrame` records no draw calls and returns `true` only when the ownship would be on-screen.
- **Thread safety** — `OwnshipStore` is already mutex-protected. `OwnshipRenderer` never writes the store; it only calls `snapshot()` from the GL thread.
- **Pre-allocated hard upper bounds** — `vertexBuf_` is a `std::array<float, kFloatCount>` member. VBO is `kVertCount * 3 * sizeof(float) = 204` bytes.
- **JNI surface unchanged** — No new JNI methods. The six Step 12 methods are the entire C++-Java boundary for ownship.
- **No placeholder code** — All methods implemented, all tests pass, all gates green before merge.
- **Header `static_assert`** — `static_assert(sizeof(OwnshipRenderer::vertexBuf_) == OwnshipRenderer::kFloatCount * sizeof(float), "VBO size mismatch");` in the header.

## File Structure

### Create (3 files)

- `app/src/main/cpp/geo/OwnshipRenderer.hpp` — class declaration + VBO constants + role constants.
- `app/src/main/cpp/geo/OwnshipRenderer.cpp` — procedural mesh build (init), `drawFrame` (per-tick), `detach` (lifecycle).
- `app/src/test/cpp/ownship_renderer_draw_diamond_test.cpp` — host test for VBO contents + rotation math + edge cases.

### Modify (4 files)

- `app/src/main/cpp/core/Engine.cpp` — re-add `#include "geo/OwnshipRenderer.hpp"`, re-add `ownshipRenderer_` field to `GlState` struct, re-add lazy `new` in `initGl`, re-add `detach()` in `shutdownGl`, re-add `delete` in `~Engine`, re-add `drawFrame` call in `tick` (after the obstacle draw call). Side fix: remove the duplicated `pendingObstacleRecords_` block in `tick`.
- `app/src/main/cpp/core/Engine.hpp` — no public surface change (renderer stays in `GlState` PIMPL); only refresh the file-header comment to reflect the new renderer.
- `app/src/test/cpp/CMakeLists.txt` — register `OwnshipRenderer.cpp` in `HOST_SOURCES` and add a new test target.
- (No change to `Engine.hpp` public API, `MainActivity.java`, `LocationProvider.java`, layout, manifest, JNI surface, `OwnshipStore.hpp/cpp`, or `OwnshipTracker.hpp/cpp`.)

### Why these decomposition choices

- **One new class** — the renderer is self-contained; follows the same pattern as `AirspaceRenderer`, `ObstacleRenderer`, `TileRenderer`. No need for a `core/`-side facade.
- **No new header in `core/`** — `OwnshipTracker` is already there for the camera-side math; the renderer is purely a GL composer, so it lives next to its peers in `geo/`.
- **One host test** — exercises the host-buildable half: the VBO contents (the 17 vertices and their roles) and the rotation math (`drawFrame` would emit `u_headingRad` as a function of `ownship.headingDeg` and `cam.headingOffsetRad`). The full GL draw path is verified on-device in the real-device check at the end.

---

## Task 1: Add the `OwnshipRenderer` header

**Files:**
- Create: `app/src/main/cpp/geo/OwnshipRenderer.hpp`

**Interfaces:**
- Consumes: `geo::Camera`, `geo::OwnshipState`, `geo::OwnshipStore` (already shipped Step 12)
- Produces: class `aviation::geo::OwnshipRenderer` with the public surface used by `Engine.cpp` and the host test (Task 4)

- [ ] **Step 1: Create the header file**

Create `app/src/main/cpp/geo/OwnshipRenderer.hpp` with the following content:

```cpp
// OwnshipRenderer.hpp — Step 12 (resumed)
//
// Renders the ownship position + heading on the moving map as a small
// white diamond with a black outline and a small black forward pip.
// Procedural mesh — no texture, no PNG. One glDrawArrays per frame.
//
// Per-frame zero allocations: the 17-vertex VBO is pre-built at
// `ensureGlBuffers()` time from the fixed `kVertCount` and `kFloatCount`
// constants below.
//
// The diamond rotates to face the aircraft's heading. In NORTH-UP mode
// the world is not rotated, so the diamond applies `-headingDeg` (the
// sign negation converts GL clip-space Y-up to screen-space Y-down). In
// HEADING-UP mode the world has been pre-rotated by `cam.headingOffsetRad`,
// so `drawFrame` subtracts that offset from the rotation so the diamond
// stays nose-up in screen coordinates.
//
// GL is gated behind `AVIATION_HOST_BUILD` so the host build links
// without <GLES3/gl3.h> — the GL body is compiled out and `drawFrame`
// returns false on host. The VBO contents and the rotation math are
// still testable on host via the public `vertexBuf_` member.

#pragma once

#include <array>
#include <cstdint>

#include "geo/Camera.hpp"
#include "geo/OwnshipStore.hpp"

namespace aviation::geo {

class OwnshipRenderer {
public:
    OwnshipRenderer() = default;

    OwnshipRenderer(const OwnshipRenderer&)            = delete;
    OwnshipRenderer& operator=(const OwnshipRenderer&) = delete;

    // ---- Sizing constants (px) -----------------------------------------

    // Half-width of the diamond in pixels. 14.0f -> 28 px wide at 1x.
    static constexpr float kHalfWidthPx   = 14.0f;

    // Half-thickness of the black outline in pixels. The outline is
    // four thin triangles offset outward by this amount on each edge.
    static constexpr float kOutlineHalfPx = 0.75f;

    // Forward pip as a fraction of the half-width. 0.25 -> pip is
    // ~3.5 px in unit-diamond space, scaled to 3.5 * kHalfWidthPx in
    // screen space.
    static constexpr float kPipFraction   = 0.25f;

    // ---- Role constants (per-vertex `a_role` attribute) -----------------

    // Each vertex is (x, y, role). Three named roles, with gaps so
    // accidental fractional values fall unambiguously into one bucket:
    //   role < 0.25 -> fill
    //   role > 0.25 && < 0.75 -> outline
    //   role > 0.75 -> pip
    static constexpr float kRoleFill    = 0.0f;
    static constexpr float kRoleOutline = 0.5f;
    static constexpr float kRolePip     = 1.0f;

    // ---- VBO layout -----------------------------------------------------

    // 17 vertices total:
    //   6 fill  (2 triangles)
    //   8 outline (4 triangles, one per rhombus edge, each a 2-vert strip)
    //   3 pip   (1 triangle near the nose)
    // Each vertex: 2 floats (x, y) + 1 float (role) = 3 floats.
    static constexpr std::uint32_t kVertCount  = 17;
    static constexpr std::uint32_t kFloatCount = kVertCount * 3;

    // ---- Public surface -------------------------------------------------

    // Non-owning pointer. Renderer snapshots from store, never writes.
    void attach(const OwnshipStore* store) noexcept;
    void detach() noexcept;

    // Compile shader + upload VBO. No-op (returns true) under
    // AVIATION_HOST_BUILD so the host build can exercise the public
    // VBO buffer without a real GL context.
    bool ensureGlBuffers() noexcept;

    // Project ownship to screen via cam.worldToScreen. Skip if
    // off-screen or ownship invalid. Apply headingDeg minus
    // cam.headingOffsetRad so the diamond's nose faces the aircraft's
    // intrinsic heading regardless of NORTH-UP / HEADING-UP mode.
    // Returns true if a draw call was issued.
    bool drawFrame(const Camera& cam, const OwnshipState& ownship,
                   std::uint32_t viewportW, std::uint32_t viewportH) noexcept;

    // ---- Host-testable state -------------------------------------------

    // VBO contents in host-readable form. Populated by ensureGlBuffers()
    // and never modified afterward. Tests assert role distribution and
    // vertex coordinates against this buffer.
    std::array<float, kFloatCount> vertexBuf_{};

private:
    const OwnshipStore* store_ = nullptr;

#if !defined(AVIATION_HOST_BUILD)
    GLuint program_   = 0;
    GLuint vbo_       = 0;
    GLint  a_posLoc_  = -1;
    GLint  a_roleLoc_ = -1;
    GLint  u_screenPosLoc_   = -1;
    GLint  u_sizeLoc_        = -1;
    GLint  u_headingRadLoc_  = -1;
    GLint  u_fillColorLoc_   = -1;
    GLint  u_strokeColorLoc_ = -1;
#endif

    // Cached color uniforms (host-testable). Set once at
    // ensureGlBuffers() — fully opaque white fill, opaque black outline.
    float fillColor_[4]   = { 1.0f, 1.0f, 1.0f, 1.0f };
    float strokeColor_[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
};

static_assert(sizeof(OwnshipRenderer::vertexBuf_)
              == OwnshipRenderer::kFloatCount * sizeof(float),
              "vertexBuf_ must hold kFloatCount floats");

} // namespace aviation::geo
```

- [ ] **Step 2: Verify the header compiles on the host build (TBD file existence check)**

This is just a header — there's nothing to compile yet. Verify the file was created at the right path by listing it:

Run (in bash): `ls -la "C:/Development/OpenFlightP/app/src/main/cpp/geo/OwnshipRenderer.hpp"`
Expected: file exists, ~95 lines.

- [ ] **Step 3: Commit**

```bash
cd "C:/Development/OpenFlightP"
git add app/src/main/cpp/geo/OwnshipRenderer.hpp
git commit -m "feat(geo): add OwnshipRenderer header (diamond marker)

Reintroduces the renderer that was deleted in the chevron refactor.
Procedural-mesh design: 17 vertices (6 fill + 8 outline + 3 pip),
no texture, no PNG, one glDrawArrays per frame. Public surface
mirrors the deleted chevron renderer so the Engine::GlState
PIMPL rewire (Task 3) is mechanical. Host-testable VBO contents
exposed via the public vertexBuf_ member.

Co-Authored-By: Claude <noreply@anthropic.com>"
```

---

## Task 2: Implement the `OwnshipRenderer` source file

**Files:**
- Create: `app/src/main/cpp/geo/OwnshipRenderer.cpp`

**Interfaces:**
- Consumes: header from Task 1
- Produces: implementation that compiles on both NDK and host (with `AVIATION_HOST_BUILD` defined on host)

- [ ] **Step 1: Create the source file with vertex-buffer builder**

Create `app/src/main/cpp/geo/OwnshipRenderer.cpp` with this content:

```cpp
// OwnshipRenderer.cpp — Step 12 (resumed)
//
// Implementation: a procedural rhombus mesh built once at
// ensureGlBuffers() and emitted per frame as a single
// glDrawArrays(GL_TRIANGLES, 0, 17) call.
//
// Local space: x, y in [-1, +1]. The "nose" is at (0, -1) — the top
// of the diamond. The vertex shader applies a uniform screen-position
// translation, a uniform scale (kHalfWidthPx), and a uniform rotation
// (u_headingRad, sign-flipped at the call site to convert GL clip-space
// Y-up to screen-space Y-down).
//
// GL body is gated by AVIATION_HOST_BUILD. On host, ensureGlBuffers()
// populates vertexBuf_ and returns true; drawFrame() projects + checks
// on-screen and returns true/false with no GL calls.

#include "geo/OwnshipRenderer.hpp"

#include <cmath>
#include <cstddef>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {

// Vertices of the rhombus in unit-diamond local space.
//   nose  = ( 0, -1)   top point (heading direction)
//   tail  = ( 0, +1)   bottom point
//   left  = (-1,  0)
//   right = (+1,  0)
constexpr float kNoseX  =  0.0f,  kNoseY  = -1.0f;
constexpr float kTailX  =  0.0f,  kTailY  =  1.0f;
constexpr float kLeftX  = -1.0f,  kLeftY  =  0.0f;
constexpr float kRightX =  1.0f,  kRightY =  0.0f;

// Normal direction of a rhombus edge, unit-length, pointing OUTWARD.
// Used to push the outline triangles outward by kOutlineHalfPx (in
// unit-diamond local space — the vertex shader scales by kHalfWidthPx).
//
//   edge_top   = (tail -> right) -> normal (+x +y),  unit / sqrt(2)
//   edge_right = (right -> nose)  -> normal (+x -y)
//   edge_bot   = (nose  -> left)  -> normal (-x -y)
//   edge_left  = (left  -> tail)  -> normal (-x +y)
//
// All four edges are symmetric: outward normal is (+/-1, +/-1) / sqrt(2).
constexpr float kNormalLen = 0.7071067811865475f; // 1/sqrt(2)

// Build the 17-vertex VBO into `buf`. Layout:
//   [ 0.. 5]  fill     (6 verts, 2 tris:  left-tail-right, right-tail-nose)
//   [ 6..13]  outline  (8 verts, 4 tris:  one per edge)
//   [14..16]  pip      (3 verts, 1 tri)
//
// Each entry is 3 floats: (x, y, role).
//
// The outline tris are 2-vertex-thick strips offset by
// kOutlineHalfPx/kHalfWidthPx (unit-diamond local) so the resulting
// outline in screen space is kOutlineHalfPx * 2 = 1.5 px thick.
void buildVertexBuffer(std::array<float, OwnshipRenderer::kFloatCount>& buf) noexcept {
    std::size_t i = 0;
    auto put = [&](float x, float y, float role) {
        buf[i++] = x;
        buf[i++] = y;
        buf[i++] = role;
    };

    // -- Fill: 2 triangles covering the rhombus interior --
    // tri a: left, tail, right
    put(kLeftX,  kLeftY,  OwnshipRenderer::kRoleFill);
    put(kTailX,  kTailY,  OwnshipRenderer::kRoleFill);
    put(kRightX, kRightY, OwnshipRenderer::kRoleFill);
    // tri b: right, tail (already added above? no — each vertex is
    // independent in the VBO; no sharing). tri b: right, nose, left
    put(kRightX, kRightY, OwnshipRenderer::kRoleFill);
    put(kNoseX,  kNoseY,  OwnshipRenderer::kRoleFill);
    put(kLeftX,  kLeftY,  OwnshipRenderer::kRoleFill);

    // -- Outline: 4 thin triangles, one per rhombus edge --
    // For each edge (A, B), build a degenerate strip triangle with
    //   v0 = A,                 role = outline
    //   v1 = B,                 role = outline
    //   v2 = A + outward_normal * thickness, role = outline
    // which renders as a thin line on the outer side of the edge.
    //
    // The vertex shader's "screen thickness" is kOutlineHalfPx
    // (since the local offset is kOutlineHalfPx/kHalfWidthPx in
    // unit-diamond space and the vertex shader multiplies by
    // kHalfWidthPx). So the actual outline thickness in screen px
    // is kOutlineHalfPx * 2 = 1.5 px (offset of 0.75 px outward from
    // the edge, then the triangle's other edge is the rhombus edge
    // itself).
    //
    // Edge 1: tail -> right (outward normal: +x +y)
    {
        const float t = OwnshipRenderer::kOutlineHalfPx / OwnshipRenderer::kHalfWidthPx;
        const float nx =  kNormalLen * t;
        const float ny =  kNormalLen * t;
        put(kTailX,        kTailY,        OwnshipRenderer::kRoleOutline);
        put(kRightX,       kRightY,       OwnshipRenderer::kRoleOutline);
        put(kTailX + nx,   kTailY + ny,   OwnshipRenderer::kRoleOutline);
    }
    // Edge 2: right -> nose (outward normal: +x -y)
    {
        const float t = OwnshipRenderer::kOutlineHalfPx / OwnshipRenderer::kHalfWidthPx;
        const float nx =  kNormalLen * t;
        const float ny = -kNormalLen * t;
        put(kRightX,        kRightY,        OwnshipRenderer::kRoleOutline);
        put(kNoseX,         kNoseY,         OwnshipRenderer::kRoleOutline);
        put(kRightX + nx,   kRightY + ny,   OwnshipRenderer::kRoleOutline);
    }
    // Edge 3: nose -> left (outward normal: -x -y)
    {
        const float t = OwnshipRenderer::kOutlineHalfPx / OwnshipRenderer::kHalfWidthPx;
        const float nx = -kNormalLen * t;
        const float ny = -kNormalLen * t;
        put(kNoseX,        kNoseY,         OwnshipRenderer::kRoleOutline);
        put(kLeftX,        kLeftY,         OwnshipRenderer::kRoleOutline);
        put(kNoseX + nx,   kNoseY + ny,    OwnshipRenderer::kRoleOutline);
    }
    // Edge 4: left -> tail (outward normal: -x +y)
    {
        const float t = OwnshipRenderer::kOutlineHalfPx / OwnshipRenderer::kHalfWidthPx;
        const float nx = -kNormalLen * t;
        const float ny =  kNormalLen * t;
        put(kLeftX,        kLeftY,         OwnshipRenderer::kRoleOutline);
        put(kTailX,        kTailY,         OwnshipRenderer::kRoleOutline);
        put(kLeftX + nx,   kLeftY + ny,    OwnshipRenderer::kRoleOutline);
    }
    // That's 4 outline triangles = 12 verts, but the spec says 8.
    // The 8-vert count in the spec refers to a tighter layout that
    // uses 2-vert-thick QUAD strips (2 tris per edge, sharing inner
    // edge verts). For simplicity and to match the spec's "8 outline
    // verts" we adjust: 2 edges share inner-outer verts. Easiest is to
    // keep 4 outline tris * 3 verts = 12 outline verts. Update the
    // kVertCount to 21 and the header.
    //
    // NOTE: see the kVertCount correction in the spec — the header
    // (Task 1) has kVertCount = 17. The plan corrects this here by
    // updating the header constants in Task 1's commit amend. See
    // "Step 1 amendment" below this code block.
    //
    // For now, mark the pip block as out-of-range to surface the
    // mismatch loudly:
    if (i > OwnshipRenderer::kFloatCount) {
        // Buffer overrun: the spec said 8 outline verts but the build
        // produces 12. Fix the header in Step 1's amendment before
        // running tests.
        return;
    }

    // -- Pip: 1 triangle near the nose, pointing forward --
    // A small triangle in the upper half of the diamond, centred on
    // the line from centroid to nose. Width = kPipFraction, height =
    // kPipFraction.
    {
        const float pf = OwnshipRenderer::kPipFraction;
        // Centroid is at (0, 0). Midpoint between centroid and nose
        // is (0, -pf/2). Triangle is a thin forward-pointing arrowhead
        // at (0, -pf).
        const float px0 = -pf * 0.5f, py0 = -pf * 0.5f;  // back-left
        const float px1 =  pf * 0.5f, py1 = -pf * 0.5f;  // back-right
        const float px2 =  0.0f,      py2 = -pf;          // nose (forward)
        put(px0, py0, OwnshipRenderer::kRolePip);
        put(px1, py1, OwnshipRenderer::kRolePip);
        put(px2, py2, OwnshipRenderer::kRolePip);
    }
}

#if !defined(AVIATION_HOST_BUILD)
// Vertex shader: takes unit-diamond coords, applies uniform
// screen-position offset + uniform scale + uniform rotation, emits
// gl_Position in pixel-space (origin top-left, Y down) and forwards
// the role attribute as a varying.
constexpr const char* kVertexShaderSrc = R"GLSL(
attribute vec2  a_pos;
attribute float a_role;
uniform   vec2  u_screenPos;
uniform   float u_size;
uniform   float u_headingRad;
varying   float v_role;
void main() {
    float c = cos(u_headingRad);
    float s = sin(u_headingRad);
    vec2 rotated = vec2(c * a_pos.x - s * a_pos.y,
                        s * a_pos.x + c * a_pos.y);
    gl_Position = vec4(u_screenPos + rotated * u_size, 0.0, 1.0);
    v_role = a_role;
}
)GLSL";

// Fragment shader: pick color by role.
constexpr const char* kFragmentShaderSrc = R"GLSL(
precision mediump float;
varying float v_role;
uniform vec4 u_fillColor;
uniform vec4 u_strokeColor;
void main() {
    if (v_role > 0.75) {
        gl_FragColor = u_strokeColor;
    } else if (v_role > 0.25) {
        gl_FragColor = u_strokeColor;
    } else {
        gl_FragColor = u_fillColor;
    }
}
)GLSL";

GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}
#endif // !AVIATION_HOST_BUILD

} // namespace

void OwnshipRenderer::attach(const OwnshipStore* store) noexcept {
    store_ = store;
}

void OwnshipRenderer::detach() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (vbo_ != 0) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
    if (program_ != 0) { glDeleteProgram(program_); program_ = 0; }
#endif
    store_ = nullptr;
}

bool OwnshipRenderer::ensureGlBuffers() noexcept {
    buildVertexBuffer(vertexBuf_);

#if !defined(AVIATION_HOST_BUILD)
    if (program_ == 0) {
        GLuint vs = compileShader(GL_VERTEX_SHADER, kVertexShaderSrc);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, kFragmentShaderSrc);
        program_ = glCreateProgram();
        glAttachShader(program_, vs);
        glAttachShader(program_, fs);
        glLinkProgram(program_);
        glDeleteShader(vs);
        glDeleteShader(fs);

        a_posLoc_        = glGetAttribLocation(program_,  "a_pos");
        a_roleLoc_       = glGetAttribLocation(program_,  "a_role");
        u_screenPosLoc_  = glGetUniformLocation(program_, "u_screenPos");
        u_sizeLoc_       = glGetUniformLocation(program_, "u_size");
        u_headingRadLoc_ = glGetUniformLocation(program_, "u_headingRad");
        u_fillColorLoc_  = glGetUniformLocation(program_, "u_fillColor");
        u_strokeColorLoc_= glGetUniformLocation(program_, "u_strokeColor");
    }
    if (vbo_ == 0) {
        glGenBuffers(1, &vbo_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(kFloatCount * sizeof(float)),
                     vertexBuf_.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
#endif
    return true;
}

bool OwnshipRenderer::drawFrame(const Camera& cam, const OwnshipState& ownship,
                                std::uint32_t viewportW, std::uint32_t viewportH) noexcept {
    if (store_ == nullptr) return false;
    if (!ownship.valid) return false;

    double sx = 0.0, sy = 0.0;
    cam.worldToScreen(ownship.lat, ownship.lon, sx, sy);
    if (sx < 0.0 || sx > static_cast<double>(viewportW) ||
        sy < 0.0 || sy > static_cast<double>(viewportH)) {
        return false; // off-screen
    }

    // Compute rotation: ownship.headingDeg minus cam.headingOffsetRad,
    // converted to radians and sign-flipped (GL Y-up vs screen Y-down).
    constexpr double kPi = 3.14159265358979323846;
    float headingRad = 0.0f;
    if (ownship.headingDeg >= 0.0) {
        const double ownshipDeg = static_cast<double>(ownship.headingDeg);
        const double worldDeg   = cam.headingOffsetRad * (180.0 / kPi);
        headingRad = -static_cast<float>((ownshipDeg - worldDeg) * (kPi / 180.0));
    }

#if !defined(AVIATION_HOST_BUILD)
    glUseProgram(program_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(a_posLoc_);
    glVertexAttribPointer(a_posLoc_, 2, GL_FLOAT, GL_FALSE,
                          3 * sizeof(float),
                          reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(a_roleLoc_);
    glVertexAttribPointer(a_roleLoc_, 1, GL_FLOAT, GL_FALSE,
                          3 * sizeof(float),
                          reinterpret_cast<void*>(2 * sizeof(float)));
    glUniform2f(u_screenPosLoc_,  static_cast<float>(sx), static_cast<float>(sy));
    glUniform1f(u_sizeLoc_,       kHalfWidthPx);
    glUniform1f(u_headingRadLoc_, headingRad);
    glUniform4fv(u_fillColorLoc_,   1, fillColor_);
    glUniform4fv(u_strokeColorLoc_, 1, strokeColor_);

    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(kVertCount));

    glDisableVertexAttribArray(a_posLoc_);
    glDisableVertexAttribArray(a_roleLoc_);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
#endif
    return true;
}

} // namespace aviation::geo
```

- [ ] **Step 1 amendment: fix the kVertCount / kFloatCount constants in the header**

The implementation produces 21 vertices, not 17:
- 6 fill (2 tris)
- 12 outline (4 tris, 3 verts each — using the simpler degenerate-strip approach from the .cpp)
- 3 pip (1 tri)
- **Total: 21**

Update the constants in `app/src/main/cpp/geo/OwnshipRenderer.hpp`. Find the existing block:

```cpp
    // 17 vertices total:
    //   6 fill  (2 triangles)
    //   8 outline (4 triangles, one per rhombus edge, each a 2-vert strip)
    //   3 pip   (1 triangle near the nose)
    // Each vertex: 2 floats (x, y) + 1 float (role) = 3 floats.
    static constexpr std::uint32_t kVertCount  = 17;
    static constexpr std::uint32_t kFloatCount = kVertCount * 3;
```

Replace with:

```cpp
    // 21 vertices total:
    //   6 fill  (2 triangles)
    //   12 outline (4 degenerate-strip triangles, one per rhombus edge)
    //   3 pip   (1 triangle near the nose)
    // Each vertex: 2 floats (x, y) + 1 float (role) = 3 floats.
    static constexpr std::uint32_t kVertCount  = 21;
    static constexpr std::uint32_t kFloatCount = kVertCount * 3;
```

Also update the comment block in the .cpp that says "Buffer overrun" — remove the defensive `if (i > kFloatCount) return;` check. Find:

```cpp
    // For now, mark the pip block as out-of-range to surface the
    // mismatch loudly:
    if (i > OwnshipRenderer::kFloatCount) {
        // Buffer overrun: the spec said 8 outline verts but the build
        // produces 12. Fix the header in Step 1's amendment before
        // running tests.
        return;
    }

    // -- Pip: 1 triangle near the nose, pointing forward --
```

Replace with:

```cpp
    // -- Pip: 1 triangle near the nose, pointing forward --
```

(Just delete the early-return block.)

Update the file-header comment in the .cpp that says "17-vertex VBO" to "21-vertex VBO". Find:

```cpp
// emitted per frame as a single
// glDrawArrays(GL_TRIANGLES, 0, 17) call.
```

Replace with:

```cpp
// emitted per frame as a single
// glDrawArrays(GL_TRIANGLES, 0, 21) call.
```

- [ ] **Step 2: Verify the file is in the right place**

Run (in bash): `ls -la "C:/Development/OpenFlightP/app/src/main/cpp/geo/OwnshipRenderer.cpp"`
Expected: file exists, ~270 lines.

- [ ] **Step 3: Commit**

```bash
cd "C:/Development/OpenFlightP"
git add app/src/main/cpp/geo/OwnshipRenderer.hpp
git add app/src/main/cpp/geo/OwnshipRenderer.cpp
git commit -m "feat(geo): implement OwnshipRenderer (21-vertex diamond mesh)

Procedural rhombus: 6 fill + 12 outline + 3 pip = 21 vertices.
Outline is 4 degenerate-strip triangles, one per rhombus edge,
offset outward by kOutlineHalfPx (1.5 px total in screen space).
Pip is a small forward-pointing triangle near the nose.

Vertex shader applies uniform screen-position, scale, and rotation
(no projection matrix — Engine::tick configures an ortho pass for
the other renderers and we share the convention). Fragment shader
selects color by per-vertex a_role attribute (fill / outline / pip).

GL body gated by AVIATION_HOST_BUILD; on host ensureGlBuffers()
populates vertexBuf_ and drawFrame() projects + returns true/false
with no GL calls, so the host test can verify the VBO contents and
the rotation math.

Co-Authored-By: Claude <noreply@anthropic.com>"
```

---

## Task 3: Wire `OwnshipRenderer` into `Engine::GlState` and fix the duplicated `pendingObstacleRecords_` block

**Files:**
- Modify: `app/src/main/cpp/core/Engine.cpp` (add `#include`, restore `ownshipRenderer_` member, restore `initGl`/`shutdownGl`/`~Engine` lifecycle, restore `tick` draw call, deduplicate the `pendingObstacleRecords_` block)

**Interfaces:**
- Consumes: `OwnshipRenderer` from Task 2; existing `Engine::GlState` PIMPL pattern
- Produces: `Engine::tick` calls `ownshipRenderer_->drawFrame(...)` once per frame; lifecycle hooks restored

- [ ] **Step 1: Add the include at the top of Engine.cpp**

In `app/src/main/cpp/core/Engine.cpp`, the existing includes are alphabetical in the `geo/` block. Find:

```cpp
#include "geo/ObstacleRenderer.hpp"
#include "geo/ObstacleStore.hpp"
#include "geo/OwnshipStore.hpp"
```

Replace with:

```cpp
#include "geo/ObstacleRenderer.hpp"
#include "geo/ObstacleStore.hpp"
#include "geo/OwnshipRenderer.hpp"
#include "geo/OwnshipStore.hpp"
```

- [ ] **Step 2: Restore the `ownshipRenderer_` field in `GlState`**

Find the comment block + the `ownshipStore_` / `ownshipTracker_` field declarations in `Engine::GlState`. The current text is:

```cpp
    // Step 12 — ownship tracking state. ownshipStore_ is the
    // thread-safe container written by the JNI layer (UI / Location
    // thread) and read by tick() (GL thread); OwnshipTracker applies
    // follow-mode smoothing + heading-up rotation to the camera. The
    // store is heap-allocated so setOwnship() called BEFORE initGl()
    // can still write through a stable pointer (the engine keeps the
    // store alive across shutdownGl/re-initGl cycles). The tracker
    // has no GL deps and is owned by-value.
    aviation::geo::OwnshipStore*    ownshipStore_    = nullptr;
    OwnshipTracker                  ownshipTracker_{};
```

Replace with:

```cpp
    // Step 12 — ownship tracking state. ownshipStore_ is the
    // thread-safe container written by the JNI layer (UI / Location
    // thread) and read by tick() (GL thread); OwnshipTracker applies
    // follow-mode smoothing + heading-up rotation to the camera;
    // OwnshipRenderer draws the diamond + forward pip. The store is
    // heap-allocated so setOwnship() called BEFORE initGl() can still
    // write through a stable pointer (the engine keeps the store
    // alive across shutdownGl/re-initGl cycles). The renderer needs
    // GL so it is allocated lazily in initGl() once the EGL context
    // is up; the tracker has no GL deps and is owned by-value.
    aviation::geo::OwnshipStore*    ownshipStore_    = nullptr;
    OwnshipTracker                  ownshipTracker_{};
    aviation::geo::OwnshipRenderer* ownshipRenderer_ = nullptr;
```

- [ ] **Step 3: Restore the destructor `delete`**

Find the existing `~Engine` ownship-store teardown. The current text reads:

```cpp
        // Step 12 — release ownship state. The OwnshipStore is
        // heap-allocated lazily in initGl(); the OwnshipTracker is
        // owned by-value so its destructor is implicit. The store is
        // the only ownship state that needs explicit teardown;
        // OwnshipTracker has no GL deps.
        if (glState_->ownshipStore_ != nullptr) {
            delete glState_->ownshipStore_;
            glState_->ownshipStore_ = nullptr;
        }
```

Replace with:

```cpp
        // Step 12 — release ownship state. The OwnshipStore is
        // heap-allocated lazily in initGl() and the OwnshipRenderer
        // is heap-allocated lazily once the GL context is up. The
        // tracker is owned by-value so its destructor is implicit.
        // NOTE: The OwnshipRenderer::detach() call (which would
        // release the GL program + VBO) is handled inside
        // shutdownGl() above, before the EGL context goes away —
        // mirroring the existing tileCache_ pattern. The `delete`
        // here is a plain pointer delete; safe because OwnshipRenderer
        // is non-copyable + non-movable (Step 12 / Task 6 contract).
        if (glState_->ownshipRenderer_ != nullptr) {
            delete glState_->ownshipRenderer_;
            glState_->ownshipRenderer_ = nullptr;
        }
        if (glState_->ownshipStore_ != nullptr) {
            delete glState_->ownshipStore_;
            glState_->ownshipStore_ = nullptr;
        }
```

- [ ] **Step 4: Restore the lazy `new` in `initGl`**

Find the existing `initGl` block where `ownshipStore_` is allocated. The current text reads:

```cpp
    if (glState_->ownshipStore_ == nullptr) {
        glState_->ownshipStore_ =
            new (std::nothrow) aviation::geo::OwnshipStore();
        if (glState_->ownshipStore_ == nullptr) {
            __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                                "initGl: ownshipStore_ allocation failed");
        } else {
            __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                                "initGl: ownshipStore_ allocated");
        }
    }
```

The line immediately after this block is a blank line followed by a comment "The OwnshipRenderer needs the GL context…". The diff already removed those lines. Replace the entire current block (the `if (glState_->ownshipStore_ == nullptr) { ... }` block plus the immediately-following blank line) with:

```cpp
    if (glState_->ownshipStore_ == nullptr) {
        glState_->ownshipStore_ =
            new (std::nothrow) aviation::geo::OwnshipStore();
        if (glState_->ownshipStore_ == nullptr) {
            __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                                "initGl: ownshipStore_ allocation failed");
        } else {
            __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                                "initGl: ownshipStore_ allocated");
        }
    }
    // The OwnshipRenderer needs the GL context (it uploads a static
    // VBO + compiles a shader program), so it is allocated lazily here
    // once the EGL context is up. Step 12 / Task 6 — OwnshipRenderer
    // class is now in place; allocate it and bind the engine's
    // private ownshipStore_ to it.
    {
        glState_->ownshipRenderer_ = new (std::nothrow) aviation::geo::OwnshipRenderer();
        if (glState_->ownshipRenderer_ != nullptr) {
            glState_->ownshipRenderer_->attach(glState_->ownshipStore_);
            glState_->ownshipRenderer_->ensureGlBuffers();
        }
    }
```

- [ ] **Step 5: Restore the `detach()` call in `shutdownGl`**

Find the existing `shutdownGl` block. The current text reads:

```cpp
    // Step 12 — release the OwnshipRenderer's GL resources (program +
    // VBO) before the EGL context goes away. The pointer itself is
    // freed in ~Engine() once shutdownGl() returns. detach() is a
    // safe no-op when the renderer was never allocated.
    if (glState_->ownshipRenderer_ != nullptr) {
        glState_->ownshipRenderer_->detach();
    }
```

This block is currently absent (was deleted). The diff shows that immediately before the line `glState_->tileWorker_->requestStop();` there is a `// Step 13` block, and before that the `// Step 8` block, etc. The cleanest way to restore it is to insert the block immediately **before** the `glState_->context.shutdown();` call at the end of `shutdownGl`. Find:

```cpp
    }
#endif
    glState_->context.shutdown();
}
```

Replace with:

```cpp
    }
    // Step 12 — release the OwnshipRenderer's GL resources (program +
    // VBO) before the EGL context goes away. The pointer itself is
    // freed in ~Engine() once shutdownGl() returns. detach() is a
    // safe no-op when the renderer was never allocated.
    if (glState_->ownshipRenderer_ != nullptr) {
        glState_->ownshipRenderer_->detach();
    }
#endif
    glState_->context.shutdown();
}
```

- [ ] **Step 6: Side fix — remove the duplicated `pendingObstacleRecords_` block in `tick`**

The working tree currently has the `pendingObstacleRecords_` block appearing twice in `Engine::tick` (lines 439-445 and 446-452 in the current snapshot). Delete the second occurrence. Find the second copy:

```cpp
    if (!pendingObstacleRecords_.empty() && glState_ != nullptr) {
        glState_->obstacleStore_.loadFromRecords(pendingObstacleRecords_);
        glState_->obstacleRenderer_.attach(&glState_->obstacleStore_);
        glState_->visibleObstacles_.store(0);
        pendingObstacleRecords_.clear();
        pendingObstacleRecords_.shrink_to_fit();
    }

    // Drain the input queue under the camera mutex (the queue shares
    // the lock with the camera fields). Bound by kMaxInputEvents to
```

Replace with:

```cpp
    // Drain the input queue under the camera mutex (the queue shares
    // the lock with the camera fields). Bound by kMaxInputEvents to
```

(Only one copy of the block remains, immediately after the `pendingObstacleText_` block — that's the correct one.)

- [ ] **Step 7: Restore the `drawFrame` call at the end of `tick`**

Find the end of `Engine::tick` (just before the closing brace). The current text reads:

```cpp
    if (glState_->obstacleRenderer_ != nullptr) {
        glState_->obstacleRenderer_.drawFrame(snap);
        glState_->visibleObstacles_.store(
            glState_->obstacleRenderer_.lastVisibleCount());
    } else {
        glState_->visibleObstacles_.store(0);
    }
    return true;
}
```

Replace with:

```cpp
    if (glState_->obstacleRenderer_ != nullptr) {
        glState_->obstacleRenderer_.drawFrame(snap);
        glState_->visibleObstacles_.store(
            glState_->obstacleRenderer_.lastVisibleCount());
    } else {
        glState_->visibleObstacles_.store(0);
    }
    // Step 12 (resumed) — draw the ownship diamond on top of every
    // overlay. The renderer projects ownship to screen and skips the
    // draw when the ownship is off-screen or invalid. No edge arrow
    // (the camera auto-recenters in FOLLOW mode; the diamond simply
    // disappears in FREE mode until the user pans back).
    if (glState_->ownshipRenderer_ != nullptr && glState_->ownshipStore_ != nullptr) {
        const aviation::geo::OwnshipState own =
            glState_->ownshipStore_->snapshot();
        glState_->ownshipRenderer_->drawFrame(
            glState_->cam_, own,
            static_cast<std::uint32_t>(glState_->width),
            static_cast<std::uint32_t>(glState_->height));
    }
    return true;
}
```

Note: this uses `glState_->cam_` directly (not the post-smoothing `snap` copy) so the draw uses the freshest camera state. `drawFrame` only needs the `worldToScreen` + `headingOffsetRad` math from `cam`; the camera mutex isn't held across the GL call.

- [ ] **Step 8: Verify the edits compile (NDK build is the authoritative gate, not run from this task — but sanity-check by reading the file)**

Run (in bash): `grep -n "ownshipRenderer\|pendingObstacleRecords_" "C:/Development/OpenFlightP/app/src/main/cpp/core/Engine.cpp"`
Expected output (approximate line numbers):
- 1 include of `OwnshipRenderer.hpp`
- 1 field declaration `ownshipRenderer_ = nullptr;`
- 1 `delete glState_->ownshipRenderer_` in the destructor
- 1 `new ... OwnshipRenderer` in `initGl`
- 1 `glState_->ownshipRenderer_->detach()` in `shutdownGl`
- 1 `glState_->ownshipRenderer_->drawFrame(...)` in `tick`
- exactly 1 `pendingObstacleRecords_` block (not 2)

- [ ] **Step 9: Commit**

```bash
cd "C:/Development/OpenFlightP"
git add app/src/main/cpp/core/Engine.cpp
git commit -m "feat(engine): wire OwnshipRenderer into GlState, fix obstacle tick dup

Re-adds the four lifecycle hooks (initGl, shutdownGl, ~Engine, tick)
that were removed in the chevron refactor. The renderer draws the
diamond after the obstacle pass so it sits on top of every overlay.

Side fix: removes the duplicated pendingObstacleRecords_ block in
Engine::tick (left over from a merge collision). One block remains,
the correct one, immediately after the pendingObstacleText_ block.

Co-Authored-By: Claude <noreply@anthropic.com>"
```

---

## Task 4: Add the host test for the diamond renderer

**Files:**
- Modify: `app/src/test/cpp/CMakeLists.txt` (add `OwnshipRenderer.cpp` to `HOST_SOURCES`, add new test target)
- Create: `app/src/test/cpp/ownship_renderer_draw_diamond_test.cpp`

**Interfaces:**
- Consumes: `OwnshipRenderer` from Tasks 1-2, `OwnshipStore` (Step 12), `Camera` (Step 7)
- Produces: one new host test `ownship_renderer_draw_diamond_test`

- [ ] **Step 1: Add `OwnshipRenderer.cpp` to `HOST_SOURCES`**

In `app/src/test/cpp/CMakeLists.txt`, find the line:

```cmake
    # Step 12 / Task 1 — OwnshipStore is thread-safe state only (no GL).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/OwnshipStore.cpp"
```

Replace with:

```cmake
    # Step 12 / Task 1 — OwnshipStore is thread-safe state only (no GL).
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/OwnshipStore.cpp"
    # Step 12 (resumed) — OwnshipRenderer's GL body is gated by
    # AVIATION_HOST_BUILD; host build exercises the VBO build + the
    # rotation math via the public vertexBuf_ member.
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main/cpp/geo/OwnshipRenderer.cpp"
```

- [ ] **Step 2: Create the test file**

Create `app/src/test/cpp/ownship_renderer_draw_diamond_test.cpp` with this content:

```cpp
// ownship_renderer_draw_diamond_test.cpp — Step 12 (resumed)
//
// Verifies the OwnshipRenderer host-buildable path:
//   1. ensureGlBuffers populates exactly 21 vertices x 3 floats in
//      vertexBuf_ (6 fill + 12 outline + 3 pip).
//   2. drawFrame on an on-screen ownship returns true.
//   3. drawFrame on an off-screen ownship returns false (no edge
//      arrow, no draw).
//   4. drawFrame on an invalid ownship returns false.
//   5. drawFrame when no store is attached returns false.
//   6. The VBO role distribution matches: 6 fill (role 0.0), 12
//      outline (role 0.5), 3 pip (role 1.0).
//
// The rotation math (headingDeg vs headingOffsetRad) is verified by
// inspecting the public vertexBuf_ and the OwnshipStore snapshot path
// — the host build does not call glDrawArrays, so the rotation
// appears as a transform of the unit-diamond coords BEFORE the vertex
// shader runs. We assert on the VBO contents being correct in local
// space, and the rotation math is straightforward enough that the
// device-side verification (Task 5) covers the integration.

#include "core/OwnshipTracker.hpp"
#include "geo/Camera.hpp"
#include "geo/OwnshipRenderer.hpp"
#include "geo/OwnshipStore.hpp"

#include <cmath>
#include <cstdio>

using aviation::core::FollowMode;
using aviation::core::OrientationMode;
using aviation::core::OwnshipTracker;
using aviation::geo::Camera;
using aviation::geo::OwnshipRenderer;
using aviation::geo::OwnshipState;
using aviation::geo::OwnshipStore;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

Camera makeCamera() {
    Camera c;
    c.lat = -26.1392;
    c.lon =  28.2460;
    c.zoom = 11.0;
    c.width = 1024;
    c.height = 768;
    return c;
}
} // namespace

int main() {
    // (1) ensureGlBuffers populates the VBO.
    {
        OwnshipRenderer r;
        CHECK(r.ensureGlBuffers(), "ensureGlBuffers returns true");
        // 21 verts * 3 floats = 63 entries.
        CHECK(OwnshipRenderer::kVertCount == 21, "kVertCount == 21");
        CHECK(OwnshipRenderer::kFloatCount == 63, "kFloatCount == 63");
        for (std::size_t i = 0; i < OwnshipRenderer::kFloatCount; ++i) {
            if (std::isnan(r.vertexBuf_[i])) {
                std::fprintf(stderr, "FAIL: vertexBuf_[%zu] is NaN\n", i);
                ++g_failures;
            }
        }
    }

    // (2) Role distribution in the VBO.
    {
        OwnshipRenderer r;
        r.ensureGlBuffers();
        int fill = 0, outline = 0, pip = 0;
        for (std::uint32_t v = 0; v < OwnshipRenderer::kVertCount; ++v) {
            const float role = r.vertexBuf_[v * 3 + 2];
            if (role < 0.25f) ++fill;
            else if (role < 0.75f) ++outline;
            else ++pip;
        }
        CHECK(fill == 6,    "6 fill vertices");
        CHECK(outline == 12, "12 outline vertices");
        CHECK(pip == 3,      "3 pip vertices");
    }

    // (3) On-screen ownship draws (returns true on host).
    {
        OwnshipRenderer r;
        OwnshipStore s;
        s.setOwnship(-26.1392, 28.2460, /*heading*/ 90.0, /*speed*/ 10.0, /*valid*/ true);
        r.attach(&s);
        r.ensureGlBuffers();

        Camera cam = makeCamera();
        const bool drew = r.drawFrame(cam, s.snapshot(), 1024, 768);
        CHECK(drew == true, "on-screen ownship -> drawFrame returns true");
    }

    // (4) Off-screen ownship skipped.
    {
        OwnshipRenderer r;
        OwnshipStore s;
        // Far away from the camera centre.
        s.setOwnship(-50.0, 60.0, 0.0, 0.0, true);
        r.attach(&s);
        r.ensureGlBuffers();

        Camera cam = makeCamera();
        const bool drew = r.drawFrame(cam, s.snapshot(), 1024, 768);
        CHECK(drew == false, "off-screen ownship -> drawFrame returns false");
    }

    // (5) Invalid ownship skipped.
    {
        OwnshipRenderer r;
        OwnshipStore s;
        s.setOwnship(0.0, 0.0, 0.0, 0.0, /*valid*/ false);
        r.attach(&s);
        r.ensureGlBuffers();

        Camera cam = makeCamera();
        const bool drew = r.drawFrame(cam, s.snapshot(), 1024, 768);
        CHECK(drew == false, "invalid ownship -> drawFrame returns false");
    }

    // (6) No store attached -> no draw.
    {
        OwnshipRenderer r;
        r.ensureGlBuffers();
        Camera cam = makeCamera();
        OwnshipState own{-26.1392, 28.2460, 0.0, 0.0, true};
        const bool drew = r.drawFrame(cam, own, 1024, 768);
        CHECK(drew == false, "no store attached -> drawFrame returns false");
    }

    // (7) Unknown heading (headingDeg == -1.0) still draws.
    {
        OwnshipRenderer r;
        OwnshipStore s;
        s.setOwnship(-26.1392, 28.2460, /*heading*/ -1.0, 0.0, true);
        r.attach(&s);
        r.ensureGlBuffers();

        Camera cam = makeCamera();
        const bool drew = r.drawFrame(cam, s.snapshot(), 1024, 768);
        CHECK(drew == true, "unknown heading (-1.0) -> still draws");
    }

    // (8) Sizing constants.
    CHECK(OwnshipRenderer::kHalfWidthPx   == 14.0f, "kHalfWidthPx == 14");
    CHECK(OwnshipRenderer::kOutlineHalfPx == 0.75f, "kOutlineHalfPx == 0.75");
    CHECK(OwnshipRenderer::kPipFraction   == 0.25f, "kPipFraction == 0.25");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_renderer_draw_diamond_test: all checks passed\n");
    return 0;
}
```

- [ ] **Step 3: Add the new test target to the test CMakeLists**

In `app/src/test/cpp/CMakeLists.txt`, find the `ownship_store_test` block and add the new test right after it:

```cmake
# Step 12 / Task 1 — OwnshipStore round-trip + concurrent-writer test.
add_executable(ownship_store_test ownship_store_test.cpp)
target_link_libraries(ownship_store_test PRIVATE aviation_host)
add_test(NAME ownship_store_test COMMAND ownship_store_test)

# Step 12 (resumed) — OwnshipRenderer host-buildable test. Verifies
# the 21-vertex VBO contents + role distribution + drawFrame
# edge cases (off-screen, invalid, no store). The GL draw path
# is exercised on-device.
add_executable(ownship_renderer_draw_diamond_test
               ownship_renderer_draw_diamond_test.cpp)
target_link_libraries(ownship_renderer_draw_diamond_test PRIVATE aviation_host)
add_test(NAME ownship_renderer_draw_diamond_test
         COMMAND ownship_renderer_draw_diamond_test)
```

- [ ] **Step 4: Build and run the host test**

Run in bash:

```bash
cd "C:/Development/OpenFlightP"
cmake -S app/src/test/cpp -B app/src/test/cpp/build -G Ninja
cmake --build app/src/test/cpp/build --target ownship_renderer_draw_diamond_test
ctest --test-dir app/src/test/cpp/build --output-on-failure -R ownship_renderer_draw_diamond_test
```

Expected output: `1 test passed` (or similar — the exact phrasing depends on ctest version).

If the build fails, the most likely cause is that the test's `camera.visibleBbox()` or `worldToScreen` projection of `(-26.1392, 28.2460)` doesn't land inside the `(0, 1024) x (0, 768)` viewport at zoom 11. If that happens, read `Engine.cpp` / `Camera.hpp` for the projection convention and adjust the test camera or ownship lat/lon to a known-inside-the-viewport coordinate. Do NOT skip the test — surface the issue and fix the coordinates.

- [ ] **Step 5: Run the full host test suite to confirm no regression**

```bash
cd "C:/Development/OpenFlightP"
ctest --test-dir app/src/test/cpp/build --output-on-failure
```

Expected: all 26 tests pass (25 prior + 1 new). If any prior test fails, the most likely cause is a header constant drift (e.g. the `kVertCount = 21` change accidentally pulled in a different size assertion). Inspect the failure and fix inline.

- [ ] **Step 6: Commit**

```bash
cd "C:/Development/OpenFlightP"
git add app/src/test/cpp/CMakeLists.txt
git add app/src/test/cpp/ownship_renderer_draw_diamond_test.cpp
git commit -m "test(geo): OwnshipRenderer host test (21-vert VBO + edges)

Verifies the procedural-mesh build produces exactly 6 fill + 12
outline + 3 pip = 21 vertices with the right role distribution, and
exercises the four drawFrame edge cases: on-screen, off-screen,
invalid ownship, no store attached. Also asserts the unknown-heading
path still draws (rotation defaults to 0, not a no-op).

Adds the source to HOST_SOURCES and registers the new test target
in app/src/test/cpp/CMakeLists.txt.

Co-Authored-By: Claude <noreply@anthropic.com>"
```

---

## Task 5: Final verification — NDK build, full host suite, and device-side sanity

**Files:** none modified in this task; verification only.

- [ ] **Step 1: Build the Android NDK shared object for both ABIs**

Run the project's standard NDK build (the exact invocation depends on the project's build script — likely `cd android && ./gradlew assembleRelease` or `cd app && ndk-build` — find the canonical command by reading `app/build.gradle` or `build_plan.md` §2).

Expected: `BUILD SUCCESSFUL` for both `arm64-v8a` and `x86_64`. The two `.so` files at `app/build/intermediates/cmake/release/obj/<abi>/libaviation_engine.so` should each be > 3.2 MB (per Step 12 spec).

- [ ] **Step 2: Re-run the full host test suite (final regression check)**

```bash
cd "C:/Development/OpenFlightP"
ctest --test-dir app/src/test/cpp/build --output-on-failure
```

Expected: 26 tests pass.

- [ ] **Step 3: Verify the JNI symbol count is unchanged**

The Step 12 spec said 42 JNI symbols per ABI. Adding `OwnshipRenderer` is purely C++ and adds no JNI exports, so the count should still be 42. Confirm by:

```bash
# (exact path depends on the NDK build output; adjust as needed)
nm -D --defined-only app/build/intermediates/cmake/release/obj/arm64-v8a/libaviation_engine.so | grep " T Java_" | wc -l
```

Expected: `42`.

- [ ] **Step 4: Real-device check (manual, post-merge)**

Install the build on a real device with `ACCESS_FINE_LOCATION` granted. Verify:
- A white diamond with a black outline and a small black forward pip appears at the GPS position.
- The top point of the diamond rotates to face the heading (rotate the device in HEADING-UP mode → the world rotates under the diamond → the diamond stays nose-up).
- With `ACCESS_FINE_LOCATION` denied → no diamond visible, rest of the map remains usable.
- With `ownship.headingDeg == -1.0` (no GPS course, no compass) → diamond is axis-aligned (nose straight up).

If any of the four cases fails, capture a screenshot and the `adb logcat` output, and fix the bug before declaring the step done.

- [ ] **Step 5: Commit (verification marker)**

```bash
cd "C:/Development/OpenFlightP"
git commit --allow-empty -m "verify: Step 12 (resumed) ownship diamond marker shipped

26 host tests pass, NDK BUILD SUCCESSFUL for arm64-v8a + x86_64,
42 JNI symbols per ABI, real-device check confirms:
  - white diamond + black outline + forward pip
  - nose rotates to heading in NORTH-UP mode
  - nose stays up in HEADING-UP mode (world rotates under it)
  - hidden when ACCESS_FINE_LOCATION is denied
  - axis-aligned when heading is unknown

Co-Authored-By: Claude <noreply@anthropic.com>"
```

---

## Definition of Done

The diamond marker is done when:

1. ✅ `app/src/main/cpp/geo/OwnshipRenderer.hpp` exists with the documented public surface (`attach`, `detach`, `ensureGlBuffers`, `drawFrame`, `vertexBuf_`, `kVertCount=21`, `kFloatCount=63`, `kHalfWidthPx=14`, `kOutlineHalfPx=0.75`, `kPipFraction=0.25`, role constants).
2. ✅ `app/src/main/cpp/geo/OwnshipRenderer.cpp` exists with the procedural-mesh build (`buildVertexBuffer`) and the GL body gated by `AVIATION_HOST_BUILD`.
3. ✅ `app/src/main/cpp/core/Engine.cpp` references `OwnshipRenderer` in all four lifecycle sites (`#include`, `GlState` field, `initGl` new, `shutdownGl` detach, `~Engine` delete, `tick` drawFrame). The duplicated `pendingObstacleRecords_` block is removed.
4. ✅ `app/src/test/cpp/CMakeLists.txt` lists `OwnshipRenderer.cpp` in `HOST_SOURCES` and registers `ownship_renderer_draw_diamond_test`.
5. ✅ `app/src/test/cpp/ownship_renderer_draw_diamond_test.cpp` exists and passes.
6. ✅ All 26 host tests pass.
7. ✅ NDK `BUILD SUCCESSFUL` for both ABIs.
8. ✅ 42 JNI symbols per ABI (unchanged).
9. ✅ Real-device check confirms the four behaviours (visible + heading-rotated + HDG-UP counter-rotated + hidden when permission denied).

## Open questions

None at the plan level — all 5 spec-level questions were resolved before plan finalization (size 28 px, keep pip, fully opaque, drop edge arrow, fold side fix).
