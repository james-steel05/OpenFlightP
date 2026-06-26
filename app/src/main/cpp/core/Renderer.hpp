// Renderer.hpp — OpenGL ES 3.00 draw composer (M5 / Step 7)
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)
//            requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Composes a RenderContext, a ShaderProgram, and a VertexBuffer. The
// `drawFrame(verts, count, rgba)` method performs the GL calls in a
// fixed order — clear, use program, bind VBO, glBufferSubData, set
// uniform, draw, swap. The shader is compiled lazily on the first
// successful draw so the renderer can be constructed before EGL is up.

#pragma once

#include <cstddef>
#include <cstdint>

namespace aviation::core {

class RenderContext;
class ShaderProgram;
class VertexBuffer;

class Renderer {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;

    Renderer(const Renderer&)            = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Bind (but do NOT own) the three dependencies. Call before any
    // drawFrame. Safe to call multiple times to retarget.
    void attach(RenderContext* ctx, VertexBuffer* vbo) noexcept;

    // Draw a single frame. `verts` is an array of `floats` (length
    // implied by `count * kFloatsPerVert`). `rgba[4]` is the clear
    // color and the shader uniform color. `count` is clamped to
    // `VertexBuffer::capacity()`.
    //
    // Returns true if the frame was issued (eglSwapBuffers OK).
    // Returns false if the context is invalid or the shader failed
    // to link — the caller can call `lastError()` for diagnostics.
    bool drawFrame(const float* verts, std::size_t count,
                   const float rgba[4]) noexcept;

    // Last error string, empty if none. Read-only.
    const char* lastError() const noexcept { return lastError_; }

private:
#if !defined(AVIATION_HOST_BUILD)
    // Allocate the GL VBO/VAO once. Returns false on GL failure.
    bool ensureGlBuffers() noexcept;
#endif

private:
    RenderContext*  ctx_       = nullptr;
    VertexBuffer*   vbo_       = nullptr;
    ShaderProgram*  program_   = nullptr; // owned, deleted in dtor
    std::uint32_t   vboId_     = 0;        // GL VBO id
    std::uint32_t   vaoId_     = 0;        // GL VAO id (GLES 3.0 req)
    // Cached uniform locations (constant for the program's lifetime).
    // Sentinel `-2` means "not yet resolved" — first drawFrame resolves
    // it via glGetUniformLocation; subsequent frames reuse the cached
    // handle. After resolve, `colorLoc_` is either `>= 0` (valid) or
    // `-1` (uniform not present in the program) — both states are
    // cached so we don't re-query every frame.
    std::int32_t    colorLoc_  = -2;
    char            lastError_[128] = {};
};

} // namespace aviation::core
