// ShaderProgram.cpp — implementation (M5 / Step 7)
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)

#include "core/ShaderProgram.hpp"

// GL ES 3.00 headers are only available in the NDK toolchain (not the
// host MinGW toolchain). Guard the GL calls so the .cpp compiles in
// both contexts — the host build skips the GL body entirely. The
// compileAndLink() / destroy() methods are still callable on host, but
// return false / no-op respectively. This lets the host test build the
// translation unit without pulling in GL headers.

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::core {

const char* ShaderProgram::vertexSource() noexcept {
    return
        "#version 300 es\n"
        "precision highp float;\n"
        "in vec2 a_pos;\n"
        "void main() {\n"
        "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
        "}\n";
}

const char* ShaderProgram::fragmentSource() noexcept {
    return
        "#version 300 es\n"
        "precision highp float;\n"
        "uniform vec4 u_color;\n"
        "out vec4 fragColor;\n"
        "void main() {\n"
        "    fragColor = u_color;\n"
        "}\n";
}

ShaderProgram::ShaderProgram() noexcept = default;

#if !defined(AVIATION_HOST_BUILD)

// Compile a single shader stage. Returns 0 on failure.
static std::uint32_t compileShader(std::uint32_t type,
                                   const char* source) noexcept {
    const std::uint32_t shader = glCreateShader(type);
    if (shader == 0u) return 0u;
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    std::int32_t status = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == 0) {
        glDeleteShader(shader);
        return 0u;
    }
    return shader;
}

#endif // !AVIATION_HOST_BUILD

bool ShaderProgram::compileAndLink() noexcept {
    if (programId_ != 0u) return true; // idempotent

#if defined(AVIATION_HOST_BUILD)
    // No GL context on host — fail gracefully so the unit test can
    // still construct ShaderProgram without a real context.
    return false;
#else
    const std::uint32_t vs = compileShader(GL_VERTEX_SHADER,
                                           vertexSource());
    if (vs == 0u) return false;
    const std::uint32_t fs = compileShader(GL_FRAGMENT_SHADER,
                                           fragmentSource());
    if (fs == 0u) {
        glDeleteShader(vs);
        return false;
    }
    programId_ = glCreateProgram();
    if (programId_ == 0u) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return false;
    }
    glAttachShader(programId_, vs);
    glAttachShader(programId_, fs);
    glLinkProgram(programId_);
    // Shaders can be deleted after link — the program retains them.
    glDeleteShader(vs);
    glDeleteShader(fs);
    std::int32_t linkStatus = 0;
    glGetProgramiv(programId_, GL_LINK_STATUS, &linkStatus);
    if (linkStatus == 0) {
        glDeleteProgram(programId_);
        programId_ = 0u;
        return false;
    }
    return true;
#endif
}

void ShaderProgram::destroy() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (programId_ != 0u) {
        glDeleteProgram(programId_);
        programId_ = 0u;
    }
#else
    programId_ = 0u;
#endif
}

} // namespace aviation::core
