// ShaderProgram.hpp — GLSL ES 3.00 vertex + fragment shader (M5 / Step 7)
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)
//            requirements_spec.md §3.2 (Requirements Traceability)
//
// Holds the shader source strings as inline literals and owns the GL
// program id after `link()`. The M5 smoke path is a flat-color triangle
// — the vertex shader passes through clip-space coordinates and the
// fragment shader outputs a uniform color set via `u_color`.

#pragma once

#include <cstdint>

namespace aviation::core {

class ShaderProgram {
public:
    ShaderProgram() noexcept;

    ShaderProgram(const ShaderProgram&)            = delete;
    ShaderProgram& operator=(const ShaderProgram&) = delete;

    // GLSL ES 3.00 vertex shader source. Passes the per-vertex `a_pos`
    // attribute straight to `gl_Position` (we upload clip-space
    // coordinates directly for the M5 smoke path).
    static const char* vertexSource() noexcept;

    // GLSL ES 3.00 fragment shader source. Outputs `u_color` (vec4) as
    // the fragment color.
    static const char* fragmentSource() noexcept;

    // Compile the two shader stages and link them into a GL program.
    // On any GL failure, returns false and logs via __android_log_print
    // (no-op on host builds without <android/log.h>). Idempotent: a
    // second call after success is a no-op.
    bool compileAndLink() noexcept;

    // True iff compileAndLink has succeeded.
    bool isLinked() const noexcept { return programId_ != 0u; }

    // GL program id (0 if not yet linked). Cast to GLuint by the caller.
    std::uint32_t programId() const noexcept { return programId_; }

    // Tear down the GL program if linked. Safe to call multiple times.
    void destroy() noexcept;

private:
    std::uint32_t programId_ = 0;
};

} // namespace aviation::core
