# Step 12 (resumed) — Ownship Diamond Marker — Design

> **For agentic workers:** This is a design spec, not an implementation plan. After user approval, invoke `superpowers:writing-plans` to produce the implementation plan.

**Goal:** Render the user's GPS location and heading on the moving map as a 28-px-wide white diamond (opaque, black outline, small black forward pip). Replaces the deleted Step 12 chevron renderer.

**Architecture:** Reintroduce `aviation::geo::OwnshipRenderer` as a procedural-mesh GL composer (no texture, no PNG). One `GL_TRIANGLES` draw call per frame. Pipeline is unchanged: `LocationProvider` (Java) → `nativeSetOwnship` → `OwnshipStore::setOwnship` (mutex) → `Engine::tick` → `OwnshipStore::snapshot` → `OwnshipTracker::applyToCamera` → `OwnshipRenderer::drawFrame`. The deleted edge-arrow behaviour is intentionally dropped (user decision); the diamond disappears when off-screen.

**Tech Stack:** C++20 (`-fno-exceptions -fno-rtti`), NDK r27, ABIs `arm64-v8a` + `x86_64`. Java 17. Android SDK 34. DO-178C DAL D style (zero-alloc render loop, pre-allocated buffers, hard upper bounds). `AVIATION_HOST_BUILD` for host/MinGW isolation.

## Global Constraints

- **C++20 with `-fno-exceptions -fno-rtti`** — NDK r27. No `try`/`catch`; no `dynamic_cast`. Use `std::optional`, `std::variant`, structured bindings, `constexpr` everywhere reasonable.
- **DO-178C DAL D zero-alloc render loop** — `Engine::tick()`, `OwnshipRenderer::drawFrame()`, and all overlay draw paths must not call `new`, `malloc`, `std::vector::push_back`, `std::string` growth, or any allocator. All buffers sized at `initGl` time.
- **PIMPL pattern (Engine::GlState)** — Reintroduced `ownshipRenderer_` lives in `Engine.cpp`'s `GlState` struct, opaque to `Engine.hpp`.
- **`AVIATION_HOST_BUILD`** — Host/MinGW builds compile without GLES. All new GL-touching code must guard with `#if !defined(AVIATION_HOST_BUILD)`. Host tests use the existing `gl_host_stub` recorder.
- **Thread safety** — `OwnshipStore` already mutex-protected. Renderer never writes the store; it only calls `snapshot()`.
- **Pre-allocated hard upper bounds** — VBO and uniform locations declared at member scope, sized at construction.
- **JNI surface unchanged** — No new JNI methods. The six Step 12 methods (`nativeSetOwnship`, `nativeSetFollowMode`, `nativeSetOrientationMode`, `nativeOwnshipState`, `nativeFollowMode`, `nativeOrientationMode`) are the entire C++-Java boundary for ownship.
- **No placeholder code** — All methods implemented, all tests pass, all gates green before merge.

---

## Section 1 — Goals & Scope

The goal is to put a visible, direction-aware ownship marker on the moving map. Specifically:

1. **Diamond marker** rendered on top of tiles / terrain / airspaces / obstacles. White **opaque** fill, black outline, small black forward pip. 28 px wide (`kHalfWidthPx = 14.0f`).
2. **Heading-up rotation** — the diamond's top point (nose) always faces the aircraft's current heading. In NORTH-UP mode the diamond rotates by `ownship.headingDeg`. In HEADING-UP mode the world has been rotated by `-ownship.headingDeg`, so the diamond applies `+ownship.headingDeg` to counter-rotate and stay nose-up in screen coordinates.
3. **Unknown heading** — when `ownship.headingDeg == -1.0` (no GPS course, no compass), the diamond is drawn axis-aligned (rotation = 0). Position is still shown.
4. **Off-screen handling** — when the ownship projects outside the viewport, the diamond is simply not drawn. No edge arrow, no snap to edge, no mirror. (User decision; matches the deleted-chevron behaviour except no replacement.)
5. **No-GPS handling** — when `ownship.valid == false`, the diamond is not drawn. The `LocationProvider` lifecycle already handles this.

### Out of scope

- **Edge indicator** — explicitly dropped; YAGNI. The existing `OwnshipTracker::applyToCamera` still snaps the camera when ownship leaves the viewport in FOLLOW mode, so the diamond is usually inside the viewport within a few frames anyway.
- **Track-up / course-up** — still deferred. Heading-up is sufficient.
- **Pulsing / blinking** — static marker. YAGNI.
- **Sizing by zoom level** — fixed 28-px size at all zooms. YAGNI.
- **Texture atlas / PNG asset** — the procedural mesh is simpler, faster, and matches the rest of the project's "compute at init, draw per frame" pattern.

### Scope-cut priority (if implementation grows)

Drop in this order:

1. Pip (the small forward triangle) — the diamond reads clearly without it.
2. Slight fill transparency — opaque white is fine.
3. Per-zoom sizing — fixed 28 px at every zoom.

Minimum viable: white-filled rhombus, black outline, no pip, axis-aligned when heading unknown.

---

## Section 2 — Architecture & Components

### 1. `OwnshipRenderer` (C++, `geo/`)

GL composer for the diamond. One pre-built VBO, one shader program, one `glDrawArrays` per frame.

```cpp
// geo/OwnshipRenderer.hpp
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

    // Half-width of the diamond in pixels. ~24 dp at default density.
    static constexpr float kHalfWidthPx = 14.0f;

    // Half-thickness of the black outline in pixels.
    static constexpr float kOutlineHalfPx = 0.75f;

    // Forward pip as a fraction of the half-width.
    static constexpr float kPipFraction  = 0.25f;

    // Pre-allocated VBO size: 17 vertices, each with (x, y, role) = 3 floats.
    // 2 fill tris (6 verts) + 4 outline tris (8 verts, 4 edges × 2) +
    // 1 pip tri (3 verts) = 17 verts. Each vert is 3 floats (xy + role).
    static constexpr std::uint32_t kVertCount  = 17;
    static constexpr std::uint32_t kFloatCount = kVertCount * 3;

    // Non-owning pointer. Renderer snapshots from store, never writes.
    void attach(const OwnshipStore* store) noexcept;
    void detach() noexcept;

    // Compile shader + upload VBO. No-op (returns true) under AVIATION_HOST_BUILD.
    bool ensureGlBuffers() noexcept;

    // Project ownship to screen via cam.worldToScreen. Skip if off-screen
    // or ownship invalid. Apply headingDeg minus cam.headingOffsetRad so
    // the diamond's nose faces the aircraft's intrinsic heading regardless
    // of NORTH-UP / HEADING-UP orientation mode.
    // Returns true if a draw call was issued.
    bool drawFrame(const Camera& cam, const OwnshipState& ownship,
                   std::uint32_t viewportW, std::uint32_t viewportH) noexcept;

private:
    const OwnshipStore* store_ = nullptr;

#if !defined(AVIATION_HOST_BUILD)
    GLuint program_   = 0;
    GLuint vbo_       = 0;
    GLint  a_posLoc_  = -1;
    GLint  a_roleLoc_ = -1;
    GLint  u_screenPosLoc_  = -1;
    GLint  u_sizeLoc_       = -1;
    GLint  u_headingRadLoc_ = -1;
    GLint  u_fillColorLoc_  = -1;
    GLint  u_strokeColorLoc_= -1;
#endif

    // VBO contents in host-testable form. Filled by ensureGlBuffers().
    std::array<float, kFloatCount> vertexBuf_{};
};

} // namespace aviation::geo
```

The header exposes the constants so the host test can assert the VBO size and the draw-call vertex count.

### 2. `Engine` integration (no public API change)

`Engine::GlState` (PIMPL in `Engine.cpp`) regains the `ownshipRenderer_` field exactly as it had under the deleted chevron renderer. The four call sites are restored:

| Site | Code |
|------|------|
| `#include` in `Engine.cpp` | `#include "geo/OwnshipRenderer.hpp"` |
| `initGl` (after `ownshipStore_` allocation) | `glState_->ownshipRenderer_ = new (std::nothrow) aviation::geo::OwnshipRenderer(); if (glState_->ownshipRenderer_ != nullptr) { glState_->ownshipRenderer_->attach(glState_->ownshipStore_); glState_->ownshipRenderer_->ensureGlBuffers(); }` |
| `shutdownGl` (before `glState_->context.shutdown()`) | `if (glState_->ownshipRenderer_ != nullptr) { glState_->ownshipRenderer_->detach(); }` |
| `~Engine` (after ownshipStore teardown) | `if (glState_->ownshipRenderer_ != nullptr) { delete glState_->ownshipRenderer_; glState_->ownshipRenderer_ = nullptr; }` |
| `Engine::tick` (after the obstacle `drawFrame` block) | `if (glState_->ownshipRenderer_ != nullptr && glState_->ownshipStore_ != nullptr) { OwnshipState ownship = glState_->ownshipStore_->snapshot(); glState_->ownshipRenderer_->drawFrame(camera_, ownship, viewportW_, viewportH_); }` |

The `OwnshipTracker` is unchanged. No `Engine.hpp` public surface change. No JNI change. No `MainActivity` change. No `LocationProvider` change. The whole feature is a self-contained renderer rewire.

### Component data-flow diagram

```
Java (UI thread)             Java (Listener thread)        C++ (GL thread)
─────────────────            ────────────────────────      ──────────────────
MainActivity ── subscribe ─► LocationManager ──onLocationChanged─► nativeSetOwnship
                                                                             │
Toggle tap ──► nativeSetFollowMode ──────────────────► OwnshipTracker.followMode_
                                                                             │
Toggle tap ──► nativeSetOrientationMode ─────────────► OwnshipTracker.orientationMode_
                                                                             │
                                          SensorManager ──onSensorChanged──► (heading source)
                                                                             │
                                                                             ▼
                                                                    Engine::tick()
                                                                             │
                                                                             ├─ OwnshipTracker.applyToCamera(ownship, dt, cam)
                                                                             │   → Camera.lat/lon/headingOffsetRad
                                                                             ├─ Tile / Terrain / Airspace / Obstacle drawFrame
                                                                             │   (each applies cam.headingOffsetRad in vertex shader)
                                                                             └─ OwnshipRenderer.drawFrame(cam, ownship, vpW, vpH)
                                                                                 → projects ownship → screen
                                                                                 → applies (headingDeg - cam.headingOffsetRad) rotation
                                                                                 → 1 × glDrawArrays(GL_TRIANGLES, 0, 17)
                                                                                 → off-screen / invalid → no draw
```

---

## Section 3 — Data Flow & Key Algorithms

### 3.1 The 17-vertex mesh (in unit-diamond local space, centred on origin)

The mesh is built once at `ensureGlBuffers()` and uploaded verbatim. Coordinates are in the range `[-1, +1]` (the half-width is applied in the vertex shader as a uniform scale).

```
Local space:
                ● (0, -1.0)        ← nose
              ╱   ╲
   (-1, 0) ●           ● (+1, 0)
            ╲       ╱
              ╲   ╱
                ● (0, +1.0)        ← tail

Each vertex: (x, y, role) — three named constants, used by both the
fragment shader and the host test:

```cpp
static constexpr float kRoleFill   = 0.0f;
static constexpr float kRoleOutline = 0.5f;
static constexpr float kRolePip     = 1.0f;
```

The fragment shader thresholds are: `< 0.25 → fill`, `> 0.25 && < 0.75 → outline`, `> 0.75 → pip`. The gaps (0.25 and 0.75) make accidental "role halfway between two states" impossible — every vertex is unambiguously one of the three.
```

The 17 vertices break down as:

| Group | Count | Triangles | Role |
|-------|------:|-----------|------|
| Fill   | 6  | 2  | The rhombus interior (white) |
| Outline | 8  | 4  | Thin black strips around each of the 4 edges |
| Pip    | 3  | 1  | Small black triangle near the nose, pointing forward |
| **Total** | **17** | **7** | One `GL_TRIANGLES` draw call |

Outline geometry: each rhombus edge is a line segment between two corners. The outline triangle for edge `A→B` is a degenerate `GL_TRIANGLES` strip: a 2-vertex-thick quad on the outer side of the edge, so it draws as a 1.5-px black line without depending on `glLineWidth` (which has unreliable support on mobile GLES drivers).

Pip geometry: a small triangle in the upper half of the diamond, centred on the `nose → centroid` axis. Default size = `0.25 × halfWidth`. Always black, so the pilot's eye snaps to the nose direction at a glance.

The exact vertex order is laid out in `OwnshipRenderer.cpp::buildVertexBuffer()` (init-time, no allocation). The host test reads `vertexBuf_` directly to assert role distribution.

### 3.2 Vertex shader

```glsl
// OwnshipRenderer.vert — embedded as a string constant
attribute vec2  a_pos;          // unit-diamond local space [-1, +1]
attribute float a_role;        // 0.0 fill, 0.5 outline, 1.0 pip
uniform   vec2  u_screenPos;   // ownship screen pos (px, top-left origin)
uniform   float u_size;        // half-width in px
uniform   float u_headingRad;  // rotation in radians (CCW in GL clip space)

varying float v_role;

void main() {
    // Rotate the unit-diamond point by u_headingRad. In GL clip space Y is
    // up, but u_screenPos comes in pixel coords (top-left origin, Y down).
    // The host code negates u_headingRad at the call site so the rotation
    // looks clockwise in pixel space, matching the screen-up = nose
    // convention used by the rest of the project.
    float c = cos(u_headingRad);
    float s = sin(u_headingRad);
    vec2 rotated = vec2(c * a_pos.x - s * a_pos.y,
                        s * a_pos.x + c * a_pos.y);
    gl_Position = vec4(u_screenPos + rotated * u_size, 0.0, 1.0);
    v_role = a_role;
}
```

Notes:
- `gl_Position` is in pixel-space (origin top-left, Y down) because `Engine::tick` configures an orthographic projection `(0, vpW, 0, vpH, -1, 1)` matching the other renderers.
- No `glLineWidth`. The outline is four thin triangles, not a line loop.
- The rotation sign convention is locked at the call site (`drawFrame`) so the shader stays simple.

### 3.3 Fragment shader

```glsl
// OwnshipRenderer.frag — embedded as a string constant
precision mediump float;
varying float v_role;
uniform vec4 u_fillColor;    // white, slightly transparent
uniform vec4 u_strokeColor;  // black, opaque

void main() {
    if (v_role > 0.75) {
        gl_FragColor = u_strokeColor; // pip
    } else if (v_role > 0.25) {
        gl_FragColor = u_strokeColor; // outline
    } else {
        gl_FragColor = u_fillColor;   // fill
    }
}
```

Colors (set once at `ensureGlBuffers`):

| Uniform | Value | Notes |
|---------|-------|-------|
| `u_fillColor`   | `vec4(1.0, 1.0, 1.0, 1.0)` | White, fully opaque (user decision) |
| `u_strokeColor` | `vec4(0.0, 0.0, 0.0, 1.0)` | Black, opaque |

### 3.4 Rotation math (the `drawFrame` call site)

```cpp
// OwnshipRenderer::drawFrame
double sx = 0.0, sy = 0.0;
cam.worldToScreen(ownship.lat, ownship.lon, sx, sy);
if (sx < 0.0 || sx > static_cast<double>(viewportW) ||
    sy < 0.0 || sy > static_cast<double>(viewportH)) {
    return false;  // off-screen
}

float headingRad = 0.0f;
if (ownship.headingDeg >= 0.0) {
    // The world has been rotated by cam.headingOffsetRad (set by
    // OwnshipTracker::applyToCamera when in HEADING-UP mode). To keep
    // the diamond's nose pointing up in screen coords, subtract the
    // world rotation and add the aircraft's intrinsic heading. The
    // sign is negated because GL Y-axis is up but pixel-space Y is
    // down.
    constexpr double kPi = 3.14159265358979323846;
    headingRad = -static_cast<float>(
        (ownship.headingDeg - cam.headingOffsetRad * 180.0 / kPi)
        * (kPi / 180.0));
}

glUseProgram(program_);
glBindBuffer(GL_ARRAY_BUFFER, vbo_);
glEnableVertexAttribArray(a_posLoc_);
glVertexAttribPointer(a_posLoc_, 2, GL_FLOAT, GL_FALSE,
                      3 * sizeof(float), reinterpret_cast<void*>(0));
glEnableVertexAttribArray(a_roleLoc_);
glVertexAttribPointer(a_roleLoc_, 1, GL_FLOAT, GL_FALSE,
                      3 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
glUniform2f(u_screenPosLoc_, static_cast<float>(sx), static_cast<float>(sy));
glUniform1f(u_sizeLoc_, kHalfWidthPx);
glUniform1f(u_headingRadLoc_, headingRad);
glUniform4fv(u_fillColorLoc_,  1, fillColor_);
glUniform4fv(u_strokeColorLoc_, 1, strokeColor_);
glDrawArrays(GL_TRIANGLES, 0, kVertCount);

glDisableVertexAttribArray(a_posLoc_);
glDisableVertexAttribArray(a_roleLoc_);
glBindBuffer(GL_ARRAY_BUFFER, 0);
glUseProgram(0);
return true;
```

The fill is fully opaque — the diamond stands out cleanly against any basemap without letting the tile texture bleed through.

### 3.5 Invariants & edge cases

| Case | Behaviour |
|------|-----------|
| `store_ == nullptr` (no `attach` yet) | Return false, no GL calls |
| `ownship.valid == false` | Return false |
| `ownship` projects outside viewport | Return false, no draw (you opted to drop the edge arrow) |
| `ownship.headingDeg == -1.0` (unknown) | `headingRad = 0.0` → axis-aligned diamond |
| `cam.headingOffsetRad == 0.0` (NORTH-UP) | Diamond rotates by `-ownship.headingDeg * π/180`. Nose faces the aircraft's heading. |
| `cam.headingOffsetRad == ownship.headingDeg * π/180` (HEADING-UP) | Net rotation = 0. Diamond is axis-aligned, nose up. World is rotated so the heading vector already points up. |
| `drawFrame` called before `ensureGlBuffers` | Return false (defensive — uniform locations would be -1) |
| GL context loss (`shutdownGl`) | `detach()` releases the program + VBO, pointer left for `~Engine` to `delete` |
| `AVIATION_HOST_BUILD` | All GL code guarded. `ensureGlBuffers` returns true. `drawFrame` records one `glDrawArrays(GL_TRIANGLES, 0, 17)` into `gl_host_stub` and returns true (when on-screen) or false (when off-screen). |
| First frame after `initGl` | `ownshipStore_` and `ownshipRenderer_` are both bound; `ensureGlBuffers` was called; the draw path is live. |

### 3.6 Side fix: duplicated `pendingObstacleRecords_` block in `Engine::tick`

The working tree has the `pendingObstacleRecords_` block appearing twice in `Engine::tick` (visible in the current diff). This is an unrelated edit collision. The renderer rewire will fold in a single fix: keep the version that resets `obstacleStore_` + `obstacleRenderer_` correctly and deletes the duplicate. No semantic change to the obstacle path.

---

## Section 4 — File Inventory

### Create (2 new files)

- `app/src/main/cpp/geo/OwnshipRenderer.hpp`
- `app/src/main/cpp/geo/OwnshipRenderer.cpp`
- `app/src/test/cpp/ownship_renderer_draw_diamond_test.cpp`

### Modify (4 files)

- `app/src/main/cpp/core/Engine.cpp` — re-add `#include`, lazy-`new` in `initGl`, `detach()` in `shutdownGl`, `delete` in `~Engine`, draw call in `tick`. Also: delete the duplicated `pendingObstacleRecords_` block.
- `app/src/main/cpp/CMakeLists.txt` — re-add `OwnshipRenderer.cpp` to the sources list.
- `app/src/test/cpp/CMakeLists.txt` — register the new test.
- (No change to `Engine.hpp`, `MainActivity.java`, `LocationProvider.java`, layout, manifest, JNI, `OwnshipStore.hpp/cpp`, or `OwnshipTracker.hpp/cpp`.)

### Estimated commit count

5 atomic commits, in order:

1. Re-add `OwnshipRenderer.hpp` and `.cpp` (procedural mesh + shaders + ortho config).
2. Wire it back into `Engine::GlState` (include, `initGl` alloc, `shutdownGl` detach, `~Engine` delete, `tick` draw call) and fix the duplicated `pendingObstacleRecords_` block.
3. Update `CMakeLists.txt` to compile the new source.
4. Add `ownship_renderer_draw_diamond_test.cpp` and register it.
5. Verification commit: all 26 host tests pass, NDK `BUILD SUCCESSFUL` for both ABIs, the diamond renders on a real device.

---

## Section 5 — Testing, Risks, and Definition of Done

### 5.1 Test plan (1 new host test, suite grows 25 → 26)

| Test | Verifies |
|------|----------|
| `ownship_renderer_draw_diamond_test` | (1) `ensureGlBuffers` returns true and populates 17 vertices × 3 floats in `vertexBuf_`. (2) On-screen ownship → exactly one `glDrawArrays(GL_TRIANGLES, 0, 17)` in `gl_host_stub`. (3) `u_headingRad == -headingDeg * π/180` in NORTH-UP mode. (4) `u_headingRad == -(headingDeg - headingOffsetDeg) * π/180` in HEADING-UP mode. (5) `ownship.headingDeg == -1.0` → `u_headingRad == 0.0`. (6) Off-screen ownship → zero draw calls. (7) Invalid ownship → zero draw calls. (8) Vertex role distribution: 6 fill, 8 outline, 3 pip (sum = 17). |

### 5.2 Existing tests preserved

All 25 current host tests must continue to pass. The change to `Engine::tick` is additive (a new draw call at the end), not subtractive. The duplicated `pendingObstacleRecords_` block fix is a no-op semantic change (the duplicate was redundant).

### 5.3 Risks & mitigations

| Risk | Likelihood | Impact | Mitigation |
|------|-----------|--------|------------|
| Diamond invisible against white basemap tiles (e.g. OSM) | Medium | Low | The black outline + slight transparency means the diamond is always visible against any basemap, including white. Verified by the `u_strokeColor` design. |
| Diamond appears "flickery" when heading source flips between GPS-course and compass | High | Low | The 1-px / 1.5-px outline is thick enough that micro-rotation deltas don't change its visual footprint. Heading jumps larger than 5° (rare) cause a one-frame visual snap, which is correct behaviour. |
| `cam.headingOffsetRad` math error causes the diamond to spin backwards in HEADING-UP mode | Low | Medium | The `ownship_renderer_draw_diamond_test` asserts the rotation math for both modes. A direct GL test on a real device in HEADING-UP mode confirms the diamond is axis-aligned. |
| VBO size mismatch between header (`kVertCount = 17`) and `vertexBuf_` (`kFloatCount = 51`) | Low | High | `static_assert(sizeof(vertexBuf_) == kFloatCount * sizeof(float))` in the header. The host test reads `vertexBuf_` directly and asserts the count. |
| `glLineWidth` is silently ignored on some Android GLES drivers | N/A | N/A | The outline is four thin triangles, not a line loop. The `glLineWidth` risk doesn't exist for this design. |
| `detach()` not called before EGL context loss → GL program leaks | Low | Medium | Same `detach()`-before-shutdown pattern as `TileCache` and the other renderers. The host test will exercise the lifecycle. |
| Z-fighting between the fill triangle and the outline triangles | Low | Low | The fill and outline are in the same draw call with the same Z. The outline tris are offset outward in screen space, not in Z. No depth-test is enabled for this pass (matches other overlay renderers). |

### 5.4 Definition of done

The diamond marker is done when:

1. All 26 host tests pass (25 prior + 1 new).
2. NDK `BUILD SUCCESSFUL` for both `arm64-v8a` and `x86_64` ABIs.
3. 42 JNI symbols per ABI (unchanged from Step 12).
4. Both `.so` files > 3.2 MB.
5. App boots on a real device with `ACCESS_FINE_LOCATION` granted → a white diamond with a black outline and a small black forward pip appears at the GPS position; the top point of the diamond rotates to face the heading; the [HDG↑] button keeps the diamond axis-aligned (nose up) when the world rotates.
6. App boots with `ACCESS_FINE_LOCATION` denied → no diamond visible; the rest of the map remains usable.
7. No new critical findings from the whole-branch review.
8. The duplicated `pendingObstacleRecords_` block in `Engine::tick` is removed (one block remains, the correct one).

---

## Open questions for user review

1. **Diamond size** — `kHalfWidthPx = 14.0f` (28 px wide). **Approved by user.**
2. **Pip** — kept. **Approved by user.**
3. **Fill transparency** — fully opaque (`1.0`). **Approved by user.**
4. **Off-screen behaviour** — diamond simply not drawn, no edge arrow, no snap. **Approved by user.**
5. **Side fix** — duplicated `pendingObstacleRecords_` block in `Engine::tick` folded into the renderer rewire. **Approved by user.**
