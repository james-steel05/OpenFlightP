// AirspaceRenderer.hpp — GL-gated batched airspace draw + class-coded
// color mapping (Step 9 / Task 3).
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// On every frame the renderer queries the bound AirspaceStore for the
// set of airspaces whose bbox intersects the visible region (bounded to
// `AirspaceStore::kMaxVisibleIds == 64`), then emits one fill draw
// (`glDrawElements(GL_TRIANGLES, ...)`) and one outline draw
// (`glDrawArrays(GL_TRIANGLE_STRIP, ...)` over a per-polygon extruded
// ring) per visible airspace. The fill uses a translucent (alpha = 32)
// class-coded color; the outline is the same RGB at full opacity
// (alpha = 255) rendered as a 3 CSS-pixel-wide solid border (miter
// join with bevel fallback at acute corners) so it stays visible at
// any zoom and DPI — GLES 3.0 line width is fixed at 1.0 on most
// drivers, so a `GL_LINE_LOOP` would be a hairline on a 3x-DPI phone.
//
// Per-frame allocations are zero: the visible-id buffer, the per-airspace
// vertex buffer, and the two shader programs are all owned by the
// renderer and lazily initialized on the first successful frame (see
// the private `ensureGlBuffers`). The per-airspace vertex buffer is
// sized to `2 * OpenAirParser::kMaxAirspaceVertices` floats (~256 KB)
// — too large for the stack on Android, so it lives on the renderer.
// On host builds (`AVIATION_HOST_BUILD` defined) the GL body is
// compiled out and `drawFrame` returns false.

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "geo/AirspaceStore.hpp"
#include "geo/Camera.hpp"
#include "parser/AirspaceTypes.hpp"

namespace aviation::geo {

struct Rgba8 { std::uint8_t r, g, b, a; };
// Mirror of the Rgba8 in Glyph5x7.hpp. The mirror is gated in
// Glyph5x7.hpp via AVIATION_RGBA8_DEFINED so the type is defined
// exactly once regardless of include order.
#define AVIATION_RGBA8_DEFINED

// Class-coded fill color for a single OpenAir class character.
// Alpha is fixed at 32 (~0.125 * 255) so the underlying tile map shows
// through. Unknown class codes fall through to a neutral grey.
Rgba8 airspaceFillColor(char classCode) noexcept;

// Class-coded outline color (same RGB as `airspaceFillColor`, but
// alpha = 255 for a crisp 1-pixel border on the line loop).
Rgba8 airspaceOutlineColor(char classCode) noexcept;

class AirspaceRenderer {
public:
    AirspaceRenderer() noexcept;
    ~AirspaceRenderer() noexcept;

    AirspaceRenderer(const AirspaceRenderer&)            = delete;
    AirspaceRenderer& operator=(const AirspaceRenderer&) = delete;

    // Bind (but do NOT own) the airspace store. Call before drawFrame.
    void attach(AirspaceStore* store) noexcept;

    // Forget the cached GL handles (fillProg, outProg). See
    // TileRenderer::detach() — the EGL context is about to die and
    // glDelete* is unsafe; zeroing the integers forces the next
    // ensureGlBuffers() to re-link the programs against the new
    // EGL context.
    void detach() noexcept;

    // Compose the next frame. Returns true on success. The visible-id
    // set is queried from the bound `AirspaceStore` against the camera's
    // `visibleBbox()` (so we only test airspaces whose bbox intersects
    // the visible viewport), capped at `kMaxVisibleIds = 64`; per
    // airspace we emit one fill draw call and one outline draw call.
    // Per-frame allocations: zero.
    //
    // On host: returns false (no real GL).
    bool drawFrame(const Camera& camera) noexcept;

    // Number of airspaces in the visible-id set from the last `drawFrame`
    // call (capped at `kMaxVisibleIds = 64`). GL-thread-only — read on the
    // same thread that called `drawFrame()`. The engine snapshots this value
    // inside `tick()` (GL thread) and publishes it to a `std::atomic` for
    // JNI-side reads via `airspacesState()`.
    std::uint32_t lastVisibleCount() const noexcept;

    // ponytail: temporary diagnostic accessors — read program handles,
    // attribute/uniform locations, and visible count for logcat
    // introspection. Remove once first-run airspace bug is fixed.
    std::uint32_t fillProg() const noexcept { return fillProg_; }
    std::uint32_t outProg()  const noexcept { return outProg_;  }
    std::int32_t  fillPosLoc()  const noexcept { return fillPosLoc_;  }
    std::int32_t  outPosLoc()   const noexcept { return outPosLoc_;   }
    std::int32_t  fillColorLoc() const noexcept { return fillColorLoc_; }

    // Re-link fill + outline programs against the current EGL context.
    // Called by Engine::initGl on re-entry after a context-loss cycle
    // (shutdownGl detaches the cached handles; this re-uploads them).
    // Idempotent: early-returns when the handles are still non-zero,
    // so it is also safe to call on first init. Mirrors the public
    // `ensureGlResources` declarations on the other overlay renderers
    // (ObstacleRenderer, AerodromeRenderer, NavaidRenderer) — all four
    // need engine-side re-entry on EGL context loss.
#if !defined(AVIATION_HOST_BUILD)
    bool ensureGlBuffers() noexcept;
#endif

private:
    AirspaceStore* store_      = nullptr;
    std::uint32_t  fillProg_   = 0;
    std::uint32_t  outProg_    = 0;
    // Cached uniform locations. Resolved once per program link inside
    // `ensureGlBuffers()` — they are constant for the program's
    // lifetime, so per-frame queries via glGetUniformLocation would be
    // wasted work. -1 means "uniform absent in this program" and is
    // cached so the per-frame draw loop skips the set on missing slots.
    std::int32_t   fillColorLoc_ = -1;
    std::int32_t   outColorLoc_  = -1;
    // Cached attribute locations, resolved once at link time. Per-frame
    // glGetAttribLocation on Mali (Samsung device detected via
    // vendor.mali.config property) returns -1 for a freshly-linked
    // program that hasn't been bound yet, which silently dropped the
    // fill pass on the first run. Resolving immediately after link is
    // the spec-correct behavior and avoids the per-frame driver race.
    // -1 is cached and the per-frame draw loop skips the slot.
    std::int32_t   fillPosLoc_   = -1;
    std::int32_t   outPosLoc_    = -1;
    // Last-frame visible-id count, exposed via lastVisibleCount().
    // Updated by drawFrame() under the same single-thread that owns
    // the GL context; the engine reads it without a lock because the
    // GL thread is the only writer.
    std::uint32_t  lastVisibleCount_ = 0;
    // Persistent buffers (per-frame allocations: zero).
    std::vector<std::uint32_t> ids_;  // capacity reserved to kMaxVisibleIds
    // 2 floats per vertex (x, y), bounded to kMaxAirspaceVertices.
    // 32768 * 2 * 4 = 256 KB — too large for the stack on Android.
    std::array<float, 2 * aviation::parser::kMaxAirspaceVertices> vertexBuf_{};
};

} // namespace aviation::geo