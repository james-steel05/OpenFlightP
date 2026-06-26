// Renderer.cpp — implementation (M5 / Step 7)
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)

#include "core/Renderer.hpp"

#include "core/RenderContext.hpp"
#include "core/ShaderProgram.hpp"
#include "core/VertexBuffer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::core {

namespace {

void setError(char* dst, std::size_t cap, const char* msg) noexcept {
    if (dst == nullptr || cap == 0) return;
    std::snprintf(dst, cap, "%s", msg);
}

} // namespace

Renderer::Renderer() noexcept = default;

Renderer::~Renderer() noexcept {
    // Tear down the GL program if one was lazily allocated.
#if !defined(AVIATION_HOST_BUILD)
    if (program_ != nullptr) {
        if (program_->isLinked()) {
            program_->destroy();
        }
        delete program_;
        program_ = nullptr;
    }
    if (vboId_ != 0u) {
        glDeleteBuffers(1, &vboId_);
        vboId_ = 0u;
    }
    if (vaoId_ != 0u) {
        glDeleteVertexArrays(1, &vaoId_);
        vaoId_ = 0u;
    }
#else
    delete program_;
    program_ = nullptr;
#endif
}

void Renderer::attach(RenderContext* ctx, VertexBuffer* vbo) noexcept {
    ctx_ = ctx;
    vbo_ = vbo;
}

#if !defined(AVIATION_HOST_BUILD)
// Allocate the GL VBO/VAO once. Returns false on GL failure.
bool Renderer::ensureGlBuffers() noexcept {
    if (vaoId_ != 0u && vboId_ != 0u) return true;
    glGenBuffers(1, &vboId_);
    glGenVertexArrays(1, &vaoId_);
    if (vboId_ == 0u || vaoId_ == 0u) {
        setError(lastError_, sizeof(lastError_),
                 "glGenBuffers/VertexArrays failed");
        return false;
    }
    glBindVertexArray(vaoId_);
    glBindBuffer(GL_ARRAY_BUFFER, vboId_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(
                     VertexBuffer::floatCapacity() * sizeof(float)),
                 nullptr, GL_DYNAMIC_DRAW);
    const GLint loc = glGetAttribLocation(program_->programId(), "a_pos");
    if (loc < 0) {
        setError(lastError_, sizeof(lastError_),
                 "a_pos attribute not found");
        return false;
    }
    glEnableVertexAttribArray(static_cast<std::uint32_t>(loc));
    glVertexAttribPointer(static_cast<std::uint32_t>(loc), 2,
                          GL_FLOAT, GL_FALSE,
                          2 * sizeof(float),
                          reinterpret_cast<void*>(0));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}
#endif

bool Renderer::drawFrame(const float* verts, std::size_t count,
                         const float rgba[4]) noexcept {
    if (ctx_ == nullptr || vbo_ == nullptr) {
        setError(lastError_, sizeof(lastError_), "renderer not attached");
        return false;
    }
    if (!ctx_->isValid()) {
        setError(lastError_, sizeof(lastError_), "context invalid");
        return false;
    }
    if (verts == nullptr || count == 0) {
        setError(lastError_, sizeof(lastError_), "no vertices");
        return false;
    }
    const std::size_t cappedCount =
        std::min(count, static_cast<std::size_t>(VertexBuffer::capacity()));
    if (cappedCount == 0) {
        setError(lastError_, sizeof(lastError_), "vertex count zeroed");
        return false;
    }

#if defined(AVIATION_HOST_BUILD)
    // No GL on host — pretend we drew.
    setError(lastError_, sizeof(lastError_), "host build: GL disabled");
    return false;
#else
    if (program_ == nullptr) {
        program_ = new (std::nothrow) ShaderProgram();
        if (program_ == nullptr) {
            setError(lastError_, sizeof(lastError_),
                     "ShaderProgram alloc failed");
            return false;
        }
    }
    if (!program_->isLinked() && !program_->compileAndLink()) {
        setError(lastError_, sizeof(lastError_),
                 "shader compile/link failed");
        return false;
    }
    if (!ensureGlBuffers()) return false;

    vbo_->reset();
    vbo_->uploadVertices(verts, cappedCount * 2);

    glBindVertexArray(vaoId_);
    glBindBuffer(GL_ARRAY_BUFFER, vboId_);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(vbo_->vertexCount() *
                                            2 * sizeof(float)),
                    vbo_->data());

    glClearColor(rgba[0], rgba[1], rgba[2], rgba[3]);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program_->programId());
    // u_color's location is constant for the program's lifetime. Resolve
    // it once on first successful link and cache the handle. -1 means
    // "uniform absent" and is cached so we don't re-query every frame.
    if (colorLoc_ == -2) {
        colorLoc_ = glGetUniformLocation(program_->programId(), "u_color");
    }
    if (colorLoc_ >= 0) {
        glUniform4f(colorLoc_, rgba[0], rgba[1], rgba[2], rgba[3]);
    }
    glDrawArrays(GL_TRIANGLES, 0,
                 static_cast<GLsizei>(vbo_->vertexCount()));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    const bool swapped = ctx_->swap();
    if (!swapped) {
        setError(lastError_, sizeof(lastError_), "eglSwapBuffers failed");
    }
    return swapped;
#endif
}

} // namespace aviation::core
