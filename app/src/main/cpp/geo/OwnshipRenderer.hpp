// OwnshipRenderer.hpp — Step 12 / Task 6
//
// GL composer for the ownship chevron + off-screen edge arrow.
//
// The chevron is a 12-vertex triangle-fan rotated to match the ownship
// heading; the edge arrow is a 9-vertex triangle-fan clipped to the
// viewport edge when the ownship projects off-screen.
//
// Host-buildable: the mesh-build path runs without GL via the
// AVIATION_HOST_BUILD guard; the GL upload path runs only on-device.
// On host, `vertexBuf_` is populated by the build helpers and the
// debug accessor `vertexBuf()` returns the buffer for testing.
//
// Per-frame allocations are zero: the 42-float vertex buffer is owned
// by the class and written in place every frame.

#pragma once

#include <array>
#include <cstdint>

#include "geo/Camera.hpp"
#include "geo/OwnshipStore.hpp"

namespace aviation::geo {

class OwnshipRenderer {
public:
    // 12 chevron verts * 2 floats (x, y) = 24 floats.
    static constexpr std::uint32_t kChevronVertCount = 12;
    // 9 arrow verts * 2 floats (x, y) = 18 floats.
    static constexpr std::uint32_t kArrowVertCount   = 9;
    // Total vertex buffer size in floats (24 + 18 = 42).
    static constexpr std::size_t   kVertexBufFloats  =
        kChevronVertCount * 2 + kArrowVertCount * 2;

    OwnshipRenderer() noexcept = default;

    OwnshipRenderer(const OwnshipRenderer&)            = delete;
    OwnshipRenderer& operator=(const OwnshipRenderer&) = delete;

    // Bind (do not own) the ownship state store. Safe to call multiple
    // times — the latest pointer wins.
    void attach(const OwnshipStore* store) noexcept;

    // Detach from the store and release GL resources. Safe to call
    // when not attached.
    void detach() noexcept;

    // Allocate GL resources (program + VBO + uniform locations).
    // Returns false on GL failure; true on host (no GL).
    bool ensureGlBuffers() noexcept;

    // Draw the chevron (+ edge arrow if off-screen). Returns true on a
    // successful draw; false if not initialised, no store, ownship
    // invalid, or zero viewport.
    //
    // `recentered` is the OwnshipTracker::lastWasSnap() flag — used
    // by the device GL path to suppress the chevron animation for one
    // frame after a snap recenter. The host build ignores it.
    bool drawFrame(const Camera& cam, const OwnshipState& own,
                   std::uint32_t viewportW, std::uint32_t viewportH,
                   bool recentered) noexcept;

    // Debug accessor: returns the pre-allocated vertex buffer (42 floats).
    // Layout:
    //   [0 .. 23]  = 12 chevron verts (x0,y0,x1,y1,...,x11,y11)
    //   [24 .. 41] = 9 arrow verts   (x0,y0,x1,y1,...,x8,y8)
    // Host tests assert on the buffer contents to verify the visible
    // chevron / arrow geometry without a real GL context.
    const float* vertexBuf() const noexcept { return vertexBuf_.data(); }

    // Debug accessor: returns the size of the vertex buffer in floats.
    static constexpr std::size_t vertexBufFloats() noexcept {
        return kVertexBufFloats;
    }

private:
    const OwnshipStore* store_ = nullptr;

#if !defined(AVIATION_HOST_BUILD)
    // GL resources (program, vertex buffer, uniform locations).
    std::uint32_t progId_         = 0u;
    std::uint32_t vbo_            = 0u;
    std::int32_t  u_viewProjLoc_  = -1;
    std::int32_t  u_colorLoc_     = -1;
    std::int32_t  u_headingUpLoc_ = -1;
#endif

    // Pre-allocated vertex buffer (DO-178C zero-alloc render loop):
    //   12 chevron verts * 2 floats (x, y) = 24 floats
    //   9 arrow verts   * 2 floats (x, y) = 18 floats
    // Total: 42 floats = 168 bytes.
    std::array<float, kVertexBufFloats> vertexBuf_{};
};

} // namespace aviation::geo