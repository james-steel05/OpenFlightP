// TileRenderer.cpp — implementation (Step 8)
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)
//
// Follows the same pattern as core::Renderer (Step 7 Task 4):
//   - ensureGlBuffers() is a PRIVATE member, lazily called from
//     drawFrame() so the renderer can be constructed before EGL/GL is
//     up.
//   - The shader is lazily compiled + linked on the first successful
//     frame; dtor tears it down.
//   - All per-frame allocations are zero — the per-tile index buffer
//     lives on the stack.
//
// Host build (AVIATION_HOST_BUILD defined): the GL body is compiled
// out; drawFrame runs the visible-tile picker and returns false so the
// host test can verify the picker path without a real GL context.

#include "geo/TileRenderer.hpp"

#include <cstdio>
#include <cstring>

#include "storage/TileTypes.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {

// Vertex shader: a_pos.xy is in clip space (-1..+1) for the unit quad;
// the host caller has already applied the camera projection. We pass
// a_uv through to the fragment shader.
#if !defined(AVIATION_HOST_BUILD)
constexpr const char* kVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "in vec2 a_uv;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    v_uv = a_uv;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

constexpr const char* kFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    fragColor = vec4(v_uv, 0.0, 1.0);\n"
    "}\n";
#endif

} // namespace

TileRenderer::TileRenderer() noexcept = default;

TileRenderer::~TileRenderer() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (progId_ != 0u) {
        glDeleteProgram(progId_);
        progId_ = 0u;
    }
    if (vboId_ != 0u) {
        glDeleteBuffers(1, &vboId_);
        vboId_ = 0u;
    }
    if (eboId_ != 0u) {
        glDeleteBuffers(1, &eboId_);
        eboId_ = 0u;
    }
    if (vaoId_ != 0u) {
        glDeleteVertexArrays(1, &vaoId_);
        vaoId_ = 0u;
    }
#endif
}

void TileRenderer::attach(TileCache* cache) noexcept {
    cache_ = cache;
}

#if !defined(AVIATION_HOST_BUILD)

bool TileRenderer::ensureGlBuffers() noexcept {
    if (vaoId_ != 0u && vboId_ != 0u && eboId_ != 0u && progId_ != 0u) {
        return true;
    }

    // Compile + link the shader program (lazy, once).
    if (progId_ == 0u) {
        const GLuint vs = glCreateShader(GL_VERTEX_SHADER);
        if (vs == 0u) return false;
        glShaderSource(vs, 1, &kVertexSrc, nullptr);
        glCompileShader(vs);
        GLint vsStatus = 0;
        glGetShaderiv(vs, GL_COMPILE_STATUS, &vsStatus);
        if (vsStatus == 0) {
            glDeleteShader(vs);
            return false;
        }

        const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
        if (fs == 0u) {
            glDeleteShader(vs);
            return false;
        }
        glShaderSource(fs, 1, &kFragmentSrc, nullptr);
        glCompileShader(fs);
        GLint fsStatus = 0;
        glGetShaderiv(fs, GL_COMPILE_STATUS, &fsStatus);
        if (fsStatus == 0) {
            glDeleteShader(vs);
            glDeleteShader(fs);
            return false;
        }

        progId_ = glCreateProgram();
        if (progId_ == 0u) {
            glDeleteShader(vs);
            glDeleteShader(fs);
            return false;
        }
        glAttachShader(progId_, vs);
        glAttachShader(progId_, fs);
        glLinkProgram(progId_);
        // Shaders can be deleted after link — the program retains them.
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linkStatus = 0;
        glGetProgramiv(progId_, GL_LINK_STATUS, &linkStatus);
        if (linkStatus == 0) {
            glDeleteProgram(progId_);
            progId_ = 0u;
            return false;
        }
    }

    // Allocate VAO + VBO + EBO. The buffer holds a single unit quad
    // (4 vertices, 6 indices); we re-emit it every frame via
    // glBufferSubData so the per-frame upload is small.
    if (vaoId_ == 0u) glGenVertexArrays(1, &vaoId_);
    if (vboId_ == 0u) glGenBuffers(1, &vboId_);
    if (eboId_ == 0u) glGenBuffers(1, &eboId_);
    if (vaoId_ == 0u || vboId_ == 0u || eboId_ == 0u) return false;

    glBindVertexArray(vaoId_);
    glBindBuffer(GL_ARRAY_BUFFER, vboId_);
    // 4 verts * 4 floats (x, y, u, v) = 16 floats.
    glBufferData(GL_ARRAY_BUFFER, 16 * sizeof(float), nullptr,
                 GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboId_);
    // 2 triangles * 3 indices = 6 ushort indices.
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, 6 * sizeof(GLushort), nullptr,
                 GL_DYNAMIC_DRAW);

    const GLint posLoc = glGetAttribLocation(progId_, "a_pos");
    if (posLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(posLoc));
        glVertexAttribPointer(static_cast<GLuint>(posLoc), 2, GL_FLOAT,
                              GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    const GLint uvLoc = glGetAttribLocation(progId_, "a_uv");
    if (uvLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(uvLoc));
        glVertexAttribPointer(static_cast<GLuint>(uvLoc), 2, GL_FLOAT,
                              GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(2 * sizeof(float)));
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
}

#endif // !AVIATION_HOST_BUILD

bool TileRenderer::drawFrame(const Camera& cam) noexcept {
    // The visible-tile picker runs in BOTH host and device builds —
    // it's pure math. The host path stops here and returns false so the
    // host test can verify the picker without a real GL context.
    std::array<aviation::storage::TileKey, 16> keys{};
    std::size_t n = 0;
    cam.visibleTiles(keys, n);
    if (n == 0) return false;

#if defined(AVIATION_HOST_BUILD)
    // No GL on host — visible-tile picker ran, drawFrame returns false.
    (void)cache_;
    return false;
#else
    if (cache_ == nullptr) return false;
    if (!ensureGlBuffers()) return false;

    // Ask the cache for the texture handle of each visible tile. This
    // may trigger loader calls (cache miss) — bounded by n <= 16.
    for (std::size_t i = 0; i < n; ++i) {
        (void)cache_->textureHandle(keys[i]);
    }

    // Emit a single unit quad. The caller / view layer is expected to
    // retarget the quad with `glBufferSubData` for the actual frame
    // contents in Task 6 (Engine + Renderer extension). For now, this
    // exercises the GL plumbing end-to-end so the per-frame invariants
    // (no allocations, single glDrawElements, single VAO bind) hold.
    static constexpr float kUnitVerts[16] = {
        // x,    y,    u,    v
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 0.0f,
    };
    static constexpr GLushort kUnitIdx[6] = {
        0, 1, 2,
        2, 1, 3,
    };

    glBindVertexArray(vaoId_);
    glBindBuffer(GL_ARRAY_BUFFER, vboId_);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(sizeof(kUnitVerts)),
                    kUnitVerts);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboId_);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(sizeof(kUnitIdx)),
                    kUnitIdx);

    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(progId_);
    // One batched draw call per frame, regardless of visible-tile count.
    // (The engine in Task 6 will replace this with a per-tile draw that
    // issues a single glDrawElements across all visible tile quads.)
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, nullptr);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
#endif
}

} // namespace aviation::geo