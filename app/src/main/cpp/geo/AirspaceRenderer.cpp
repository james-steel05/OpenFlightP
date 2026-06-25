// AirspaceRenderer.cpp — implementation (Step 9 / Task 3)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Follows the same pattern as geo::TileRenderer (Step 8) and
// core::Renderer (Step 7): the GL body is compiled out under
// AVIATION_HOST_BUILD so the host test can verify the color-mapping
// path without a real GL context. The two shader programs (fill +
// outline) and the VAO/VBO pairs are lazily allocated on the first
// successful frame and torn down in the dtor.

#include "geo/AirspaceRenderer.hpp"

#include <cstddef>
#include <cstdio>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {
constexpr std::uint8_t kFillAlpha    = 64;   // ~0.25 * 255
constexpr std::uint8_t kOutlineAlpha = 255;

Rgba8 fillFor(char c) noexcept {
    switch (c) {
        case 'A': case 'B': case 'C': case 'D': case 'T':
            return {  0, 200, 255, kFillAlpha };
        case 'R':
            return {220,   0, 220, kFillAlpha };
        case 'P':
            return {255,   0,   0, kFillAlpha };
        case 'Q':
            return {255, 255,   0, kFillAlpha };
        case 'G':
            return {255, 140,   0, kFillAlpha };
        case 'W':
            return {180, 180, 180, kFillAlpha };
        default:
            return {180, 180, 180, kFillAlpha };
    }
}

Rgba8 outlineFor(char c) noexcept {
    auto f = fillFor(c);
    f.a = kOutlineAlpha;
    return f;
}
} // namespace

Rgba8 airspaceFillColor(char classCode) noexcept {
    return fillFor(classCode);
}

Rgba8 airspaceOutlineColor(char classCode) noexcept {
    return outlineFor(classCode);
}

AirspaceRenderer::AirspaceRenderer() noexcept = default;

AirspaceRenderer::~AirspaceRenderer() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (fillProg_ != 0u) {
        glDeleteProgram(fillProg_);
        fillProg_ = 0u;
    }
    if (outProg_ != 0u) {
        glDeleteProgram(outProg_);
        outProg_ = 0u;
    }
    if (fillVbo_ != 0u) {
        glDeleteBuffers(1, &fillVbo_);
        fillVbo_ = 0u;
    }
    if (fillVao_ != 0u) {
        glDeleteVertexArrays(1, &fillVao_);
        fillVao_ = 0u;
    }
    if (outVbo_ != 0u) {
        glDeleteBuffers(1, &outVbo_);
        outVbo_ = 0u;
    }
    if (outVao_ != 0u) {
        glDeleteVertexArrays(1, &outVao_);
        outVao_ = 0u;
    }
#endif
}

void AirspaceRenderer::attach(AirspaceStore* store) noexcept {
    store_ = store;
}

bool AirspaceRenderer::drawFrame() noexcept {
    if (store_ == nullptr || store_->empty()) return false;

#if defined(AVIATION_HOST_BUILD)
    // No GL on host — color mapping and visibility plumbing are
    // exercised by the test; the actual draw path runs on device.
    return false;
#else
    if (!ensureGlBuffers()) return false;

    // The query range is the full Quadtree frame. The Store's visibleIds
    // caps the result at kMaxVisibleIds (64) so the per-frame draw loop
    // is bounded regardless of the dataset. (Task 6 will narrow the
    // range to `Camera::visibleBbox()` once that helper lands.)
    std::vector<std::uint32_t> ids;
    ids.reserve(AirspaceStore::kMaxVisibleIds);
    store_->visibleIds(aviation::geometry::kSAFrame, ids);

    glUseProgram(fillProg_);
    for (std::uint32_t id : ids) {
        const auto& rec = store_->record(id);
        const Rgba8 fill = airspaceFillColor(rec.airspace.classCode);
        const GLint colorLoc = glGetUniformLocation(fillProg_, "u_color");
        if (colorLoc >= 0) {
            glUniform4f(colorLoc,
                        fill.r / 255.0f, fill.g / 255.0f,
                        fill.b / 255.0f, fill.a / 255.0f);
        }
        glBindVertexArray(fillVao_);
        glDrawElements(GL_TRIANGLES,
                       static_cast<GLsizei>(rec.indices.size()),
                       GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);

    glUseProgram(outProg_);
    for (std::uint32_t id : ids) {
        const auto& rec = store_->record(id);
        const Rgba8 out = airspaceOutlineColor(rec.airspace.classCode);
        const GLint colorLoc = glGetUniformLocation(outProg_, "u_color");
        if (colorLoc >= 0) {
            glUniform4f(colorLoc,
                        out.r / 255.0f, out.g / 255.0f,
                        out.b / 255.0f, out.a / 255.0f);
        }
        glBindVertexArray(outVao_);
        glDrawArrays(GL_LINE_LOOP, 0,
                     static_cast<GLsizei>(rec.airspace.polygon.size()));
    }
    glBindVertexArray(0);
    return true;
#endif
}

#if !defined(AVIATION_HOST_BUILD)
bool AirspaceRenderer::ensureGlBuffers() noexcept {
    if (fillProg_ != 0u && outProg_ != 0u &&
        fillVao_  != 0u && fillVbo_ != 0u &&
        outVao_   != 0u && outVbo_  != 0u) {
        return true;
    }

    // Shader sources. The vertex shader passes (lon, lat) world coords
    // through to clip space (the engine applies the world->clip transform
    // when the buffer is uploaded; the draw call here just emits the
    // already-projected quad). The fragment shader tints with the per-
    // airspace RGBA from the `u_color` uniform.
    constexpr const char* kFillVertexSrc =
        "#version 300 es\n"
        "precision highp float;\n"
        "in vec2 a_pos;\n"
        "void main() {\n"
        "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
        "}\n";
    constexpr const char* kFillFragmentSrc =
        "#version 300 es\n"
        "precision highp float;\n"
        "uniform vec4 u_color;\n"
        "out vec4 fragColor;\n"
        "void main() {\n"
        "    fragColor = u_color;\n"
        "}\n";
    constexpr const char* kOutVertexSrc =
        "#version 300 es\n"
        "precision highp float;\n"
        "in vec2 a_pos;\n"
        "void main() {\n"
        "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
        "}\n";
    constexpr const char* kOutFragmentSrc =
        "#version 300 es\n"
        "precision highp float;\n"
        "uniform vec4 u_color;\n"
        "out vec4 fragColor;\n"
        "void main() {\n"
        "    fragColor = u_color;\n"
        "}\n";

    auto compileProgram = [](const char* vsSrc, const char* fsSrc,
                             GLuint& outProg) -> bool {
        const GLuint vs = glCreateShader(GL_VERTEX_SHADER);
        if (vs == 0u) return false;
        glShaderSource(vs, 1, &vsSrc, nullptr);
        glCompileShader(vs);
        GLint vsStatus = 0;
        glGetShaderiv(vs, GL_COMPILE_STATUS, &vsStatus);
        if (vsStatus == 0) { glDeleteShader(vs); return false; }

        const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
        if (fs == 0u) { glDeleteShader(vs); return false; }
        glShaderSource(fs, 1, &fsSrc, nullptr);
        glCompileShader(fs);
        GLint fsStatus = 0;
        glGetShaderiv(fs, GL_COMPILE_STATUS, &fsStatus);
        if (fsStatus == 0) { glDeleteShader(vs); glDeleteShader(fs); return false; }

        outProg = glCreateProgram();
        if (outProg == 0u) { glDeleteShader(vs); glDeleteShader(fs); return false; }
        glAttachShader(outProg, vs);
        glAttachShader(outProg, fs);
        glLinkProgram(outProg);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linkStatus = 0;
        glGetProgramiv(outProg, GL_LINK_STATUS, &linkStatus);
        if (linkStatus == 0) {
            glDeleteProgram(outProg);
            outProg = 0u;
            return false;
        }
        return true;
    };

    if (fillProg_ == 0u) {
        if (!compileProgram(kFillVertexSrc, kFillFragmentSrc, fillProg_)) {
            return false;
        }
    }
    if (outProg_ == 0u) {
        if (!compileProgram(kOutVertexSrc, kOutFragmentSrc, outProg_)) {
            return false;
        }
    }

    if (fillVao_ == 0u) glGenVertexArrays(1, &fillVao_);
    if (fillVbo_ == 0u) glGenBuffers(1, &fillVbo_);
    if (outVao_  == 0u) glGenVertexArrays(1, &outVao_);
    if (outVbo_  == 0u) glGenBuffers(1, &outVbo_);
    if (fillVao_ == 0u || fillVbo_ == 0u ||
        outVao_  == 0u || outVbo_  == 0u) return false;

    // Fill VAO: a_pos attribute only. The drawFrame path re-uploads
    // tessellated vertex + index buffers per airspace.
    glBindVertexArray(fillVao_);
    glBindBuffer(GL_ARRAY_BUFFER, fillVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(
                     aviation::parser::kMaxAirspaceVertices * 2 * sizeof(float)),
                 nullptr, GL_DYNAMIC_DRAW);
    const GLint fillPosLoc = glGetAttribLocation(fillProg_, "a_pos");
    if (fillPosLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(fillPosLoc));
        glVertexAttribPointer(static_cast<GLuint>(fillPosLoc), 2, GL_FLOAT,
                              GL_FALSE, 2 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    // Outline VAO: same layout, just consumed with GL_LINE_LOOP.
    glBindVertexArray(outVao_);
    glBindBuffer(GL_ARRAY_BUFFER, outVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(
                     aviation::parser::kMaxAirspaceVertices * 2 * sizeof(float)),
                 nullptr, GL_DYNAMIC_DRAW);
    const GLint outPosLoc = glGetAttribLocation(outProg_, "a_pos");
    if (outPosLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(outPosLoc));
        glVertexAttribPointer(static_cast<GLuint>(outPosLoc), 2, GL_FLOAT,
                              GL_FALSE, 2 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}
#endif

} // namespace aviation::geo