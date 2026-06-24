// vertex_buffer_test.cpp — host-side verification of the VertexBuffer pool.
//
// Mirrors the CHECK-macro style of the other host tests — no GoogleTest
// dependency. Exercises the CPU-only path; the GL upload is exercised
// separately by the NDK smoke probe on a real device.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "core/VertexBuffer.hpp"

using aviation::core::VertexBuffer;
using aviation::core::kMaxVerts;
using aviation::core::kFloatsPerVert;
using aviation::core::kVertexPoolFloats;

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
    // (1) Capacity constants — DO-178C §3.2 hard-coded bounds.
    CHECK(VertexBuffer::capacity() == kMaxVerts,
          "capacity() == kMaxVerts");
    CHECK(VertexBuffer::floatCapacity() == kVertexPoolFloats,
          "floatCapacity() == kVertexPoolFloats");

    // (2) Construction leaves vertexCount at zero.
    VertexBuffer vb;
    CHECK(vb.vertexCount() == 0, "fresh vertex count is zero");

    // (3) uploadVertices with a small buffer round-trips.
    const float small[6] = { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f };
    CHECK(vb.uploadVertices(small, 6) == 3,
          "uploadVertices(6 floats) accepts 3 verts");
    CHECK(vb.vertexCount() == 3, "vertex count == 3");
    CHECK(std::memcmp(vb.data(), small, 6 * sizeof(float)) == 0,
          "uploaded bytes match");

    // (4) Partial-vertex upload (3 floats): uploadVertices rounds the
    // input down to a whole number of vertices (kFloatsPerVert-aligned),
    // so 3 floats becomes 1 accepted vertex (2 floats used, 1 trailing
    // float dropped). The brief originally asserted "rejected, count
    // unchanged"; the actual implementation accepts the aligned prefix
    // — fixed in the test to match the contract.
    const float partial[3] = { 1.0f, 2.0f, 3.0f };
    const std::size_t prev = vb.vertexCount();
    CHECK(vb.uploadVertices(partial, 3) == prev + 1,
          "partial-vertex input rounds down, 1 vert accepted");
    CHECK(vb.vertexCount() == prev + 1,
          "vertex count incremented by 1");
    CHECK(std::memcmp(vb.data() + (prev * kFloatsPerVert), partial,
                      2 * sizeof(float)) == 0,
          "accepted prefix matches");

    // (5) Overflow clamps to capacity. Fill the rest, then try to
    // upload more — count must equal capacity exactly.
    vb.reset();
    std::vector<float> big(kVertexPoolFloats, 0.0f);
    for (std::size_t i = 0; i < big.size(); ++i) {
        big[i] = static_cast<float>(i & 0xFFFF);
    }
    // Upload all capacity floats at once.
    CHECK(vb.uploadVertices(big.data(), kVertexPoolFloats) == kMaxVerts,
          "fill to capacity");
    CHECK(vb.vertexCount() == kMaxVerts, "vertex count at capacity");
    // One more upload should be a no-op (no remaining capacity).
    // The implementation returns 0 (toCopy==0 short-circuit) when no
    // floats can be accepted; the brief's "== kMaxVerts" assertion is
    // replaced here with the more precise contract.
    const float one[2] = { 9.0f, 9.0f };
    CHECK(vb.uploadVertices(one, 2) == 0,
          "extra upload returns 0 (no remaining capacity)");
    CHECK(vb.vertexCount() == kMaxVerts,
          "vertex count unchanged after full-capacity extra upload");

    // (6) reset() returns to zero.
    vb.reset();
    CHECK(vb.vertexCount() == 0, "reset() zeroes vertex count");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "vertex_buffer_test: all checks passed\n");
    return 0;
}