// gl_host_stub.cpp — host-side no-op GL symbols (Step 8).
//
// TileCache.cpp's GL paths are gated by AVIATION_HOST_BUILD; this file
// provides the symbols they would otherwise reference. Returns fake
// handles from a monotonic counter so cache tests can verify "texture
// handle X != 0" without a real GL context.
//
// This file is HOST-BUILD ONLY; do not link into the Android .so.

#include <cstdint>

namespace {
std::uint32_t g_next = 1;
}

extern "C" {
void host_glGenTextures(std::int32_t n, std::uint32_t* textures) {
    for (std::int32_t i = 0; i < n; ++i) {
        textures[i] = g_next++;
    }
}
void host_glDeleteTextures(std::int32_t n, const std::uint32_t* textures) {
    (void)n; (void)textures;
}
void host_glBindTexture(std::uint32_t, std::uint32_t) {}
void host_glTexImage2D(std::uint32_t, int, int, int, int, int,
                       std::uint32_t, std::uint32_t, const void*) {}
} // extern "C"
