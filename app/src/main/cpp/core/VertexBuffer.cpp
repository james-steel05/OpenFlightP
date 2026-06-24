// VertexBuffer.cpp — implementation (M5 / Step 7)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)

#include "core/VertexBuffer.hpp"

#include <algorithm>
#include <cstring>

namespace aviation::core {

VertexBuffer::VertexBuffer() noexcept {
    // pool_ is zero-initialized by the in-class default. No other work
    // is needed at construction; the pool is fully sized at compile time.
}

std::size_t VertexBuffer::uploadVertices(const float* src,
                                         std::size_t floats) noexcept {
    if (src == nullptr || floats == 0) return 0;
    // Round down to a whole number of vertices. A partial vertex would
    // corrupt the GL draw call (the driver expects kFloatsPerVert-aligned
    // counts).
    const std::size_t alignedFloats =
            (floats / kFloatsPerVert) * kFloatsPerVert;
    const std::size_t remainingFloats =
            kVertexPoolFloats - (vertexCount_ * kFloatsPerVert);
    const std::size_t toCopy = std::min(alignedFloats, remainingFloats);
    if (toCopy == 0) return 0;
    std::memcpy(pool_ + (vertexCount_ * kFloatsPerVert), src,
                toCopy * sizeof(float));
    vertexCount_ += toCopy / kFloatsPerVert;
    return vertexCount_;
}

void VertexBuffer::reset() noexcept {
    vertexCount_ = 0;
}

std::size_t VertexBuffer::vertexCount() const noexcept {
    return vertexCount_;
}

const float* VertexBuffer::data() const noexcept {
    return pool_;
}

const float* VertexBuffer::storage() const noexcept {
    return pool_;
}

} // namespace aviation::core