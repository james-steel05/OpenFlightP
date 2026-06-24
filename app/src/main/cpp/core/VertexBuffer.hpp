// VertexBuffer.hpp — pre-allocated CPU-side vertex pool (M5 / Step 7)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            project_plan_scope.md §3 (Unified OpenGL ES Renderer)
//
// Holds a fixed-capacity float pool reserved at construction. The pool
// is NEVER resized after construction — every per-frame draw uploads
// into the same buffer via `uploadVertices` + `glBufferSubData`.
//
// All operations are noexcept. No allocations happen after the ctor.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aviation::core {

// Hard upper bound on the number of vertices drawable in a single
// frame (DO-178C §3.2 + requirements_spec.md §3.1). 16384 vertices =
// 5460 triangles, well above any realistic per-frame triangle count
// for an M5 smoke path.
inline constexpr std::size_t kMaxVerts       = 16384;

// (x, y) per vertex. The vertex shader applies the Mercator projection
// (mercatorNDC.x = lon, mercatorNDC.y = lat) — but for the M5 smoke
// path the renderer uploads clip-space coordinates directly.
inline constexpr std::size_t kFloatsPerVert  = 2;

// Total float capacity = kMaxVerts * kFloatsPerVert.
inline constexpr std::size_t kVertexPoolFloats = kMaxVerts * kFloatsPerVert;

class VertexBuffer {
public:
    VertexBuffer() noexcept;

    VertexBuffer(const VertexBuffer&)            = delete;
    VertexBuffer& operator=(const VertexBuffer&) = delete;

    // The whole pool lives in a fixed-size array — no heap, no realloc.
    // (Vector reserve is a heap; we use a real array member instead.)

    // Copy `floats` (clamped to remaining capacity) into the pool and
    // bump the vertex count. Returns the number of vertices actually
    // accepted (rounded down to a multiple of kFloatsPerVert).
    std::size_t uploadVertices(const float* src, std::size_t floats) noexcept;

    // Reset vertex count to zero. Does not zero the backing storage —
    // the next upload will overwrite.
    void reset() noexcept;

    // Number of vertices currently in use (= floats / kFloatsPerVert).
    std::size_t vertexCount() const noexcept;

    // Total vertex capacity (kMaxVerts).
    static constexpr std::size_t capacity() noexcept { return kMaxVerts; }

    // Total float capacity (kMaxVerts * kFloatsPerVert).
    static constexpr std::size_t floatCapacity() noexcept { return kVertexPoolFloats; }

    // Pointer to the start of the in-use region. Length in floats
    // is `vertexCount() * kFloatsPerVert`.
    const float* data() const noexcept;

    // Pointer to the full backing storage (capacity = floatCapacity()).
    // Used by the GL upload path to call glBufferSubData once per frame.
    const float* storage() const noexcept;

private:
    float       pool_[kVertexPoolFloats] = {};
    std::size_t vertexCount_             = 0;
};

} // namespace aviation::core