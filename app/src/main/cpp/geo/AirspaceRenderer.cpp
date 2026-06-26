// AirspaceRenderer.cpp — implementation (Step 9 / Task 3)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Follows the same pattern as geo::TileRenderer (Step 8) and
// core::Renderer (Step 7): the GL body is compiled out under
// AVIATION_HOST_BUILD so the host test can verify the color-mapping
// path without a real GL context. The two shader programs are lazily
// compiled + linked on the first successful frame and torn down in
// the dtor.
//
// Per-airspace vertex data is uploaded via client-side pointers
// (`glVertexAttribPointer` with a RAM pointer) every frame, using the
// pre-allocated `vertexBuf_` member — no VBO is required. The visible-
// id buffer is also a pre-allocated member (`ids_`), reserved to
// `AirspaceStore::kMaxVisibleIds` so the per-frame draw loop performs
// zero heap allocations.

#include "geo/AirspaceRenderer.hpp"

#include "geometry/Quadtree.hpp"

#include <cstddef>
#include <cstdio>
#include <algorithm>
#include <cstdint>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {
constexpr std::uint8_t kFillAlpha    = 64;   // ~0.25 * 255
constexpr std::uint8_t kOutlineAlpha = 255;

// South Africa operational frame (matches geometry::kSAFrame). The
// vertex shader passes (x, y) through to clip space; we map lat/lon
// to clip coords here so the polygons land inside [-1, +1]^2.
constexpr double kFrameMinLat = -35.0;
constexpr double kFrameMaxLat = -22.0;
constexpr double kFrameMinLon =  16.0;
constexpr double kFrameMaxLon =  33.0;
constexpr double kFrameLonSpan = kFrameMaxLon - kFrameMinLon;  // 17.0
constexpr double kFrameLatSpan = kFrameMaxLat - kFrameMinLat;  // 13.0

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

AirspaceRenderer::AirspaceRenderer() noexcept {
    // Reserve the visible-id buffer once; the per-frame draw loop never
    // re-allocates. Cap at AirspaceStore::kMaxVisibleIds (64).
    ids_.reserve(AirspaceStore::kMaxVisibleIds);
}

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
#endif
}

void AirspaceRenderer::attach(AirspaceStore* store) noexcept {
    store_ = store;
}

std::uint32_t AirspaceRenderer::lastVisibleCount() const noexcept {
    return lastVisibleCount_;
}

bool AirspaceRenderer::drawFrame(const Camera& camera) noexcept {
    if (store_ == nullptr || store_->empty()) {
        lastVisibleCount_ = 0;
        return false;
    }

#if defined(AVIATION_HOST_BUILD)
    // No GL on host — color mapping and visibility plumbing are
    // exercised by the test; the actual draw path runs on device.
    // Still run the bbox query so host-side callers (e.g. tests) can
    // inspect lastVisibleCount_ via the accessor.
    {
        const aviation::geometry::Bounds<double> bbox = camera.visibleBbox();
        ids_.clear();
        store_->visibleIds(bbox, ids_);
        if (ids_.size() > AirspaceStore::kMaxVisibleIds) {
            ids_.resize(AirspaceStore::kMaxVisibleIds);
        }
        lastVisibleCount_ = static_cast<std::uint32_t>(ids_.size());
    }
    (void)camera;
    return false;
#else
    if (!ensureGlBuffers()) {
        lastVisibleCount_ = 0;
        return false;
    }

    // Step 9 / Task 4: query against the camera's visibleBbox() so we
    // don't ask "is this airspace visible?" for every airspace in the
    // dataset on every frame. The Store's visibleIds() caps the result
    // at kMaxVisibleIds (64) so the per-frame draw loop is bounded
    // regardless of the dataset or camera position.
    ids_.clear();
    const aviation::geometry::Bounds<double> bbox = camera.visibleBbox();
    store_->visibleIds(bbox, ids_);
    if (ids_.size() > AirspaceStore::kMaxVisibleIds) {
        ids_.resize(AirspaceStore::kMaxVisibleIds);
    }
    lastVisibleCount_ = static_cast<std::uint32_t>(ids_.size());
    if (ids_.empty()) return true;

    // Resolve the attribute locations once per frame (they're constants
    // for the program lifetime but cheap to query, and we already have
    // the programs bound).
    const GLint fillPosLoc = glGetAttribLocation(fillProg_, "a_pos");
    const GLint outPosLoc  = glGetAttribLocation(outProg_,  "a_pos");

    glUseProgram(fillProg_);
    for (std::uint32_t id : ids_) {
        const auto& rec = store_->record(id);
        const Rgba8 fill = airspaceFillColor(rec.airspace.classCode);
        // fillColorLoc_ is resolved once at link time; -1 is cached and
        // means the uniform was removed by the linker, so we skip the
        // set entirely (the fragment shader has a fallback default).
        if (fillColorLoc_ >= 0) {
            glUniform4f(fillColorLoc_,
                        fill.r / 255.0f, fill.g / 255.0f,
                        fill.b / 255.0f, fill.a / 255.0f);
        }
        if (fillPosLoc < 0) continue;
        // Convert polygon (lat, lon) into clip-space (x, y) into
        // vertexBuf_ (bounded by kMaxAirspaceVertices).
        const std::size_t polyN = std::min(rec.airspace.polygon.size(),
            static_cast<std::size_t>(
                aviation::parser::kMaxAirspaceVertices));
        for (std::size_t i = 0; i < polyN; ++i) {
            const auto& v = rec.airspace.polygon[i];
            vertexBuf_[2 * i    ] = clipX(v.lon);
            vertexBuf_[2 * i + 1] = clipY(v.lat);
        }
        glVertexAttribPointer(static_cast<GLuint>(fillPosLoc), 2,
                              GL_FLOAT, GL_FALSE, 0,
                              vertexBuf_.data());
        glEnableVertexAttribArray(static_cast<GLuint>(fillPosLoc));
        // Fill uses the pre-computed earcut indices from the record.
        glDrawElements(GL_TRIANGLES,
                       static_cast<GLsizei>(rec.indices.size()),
                       GL_UNSIGNED_INT,
                       rec.indices.data());
    }
    if (fillPosLoc >= 0) {
        glDisableVertexAttribArray(static_cast<GLuint>(fillPosLoc));
    }

    glUseProgram(outProg_);
    for (std::uint32_t id : ids_) {
        const auto& rec = store_->record(id);
        const Rgba8 out = airspaceOutlineColor(rec.airspace.classCode);
        // outColorLoc_ is resolved once at link time; -1 is cached and
        // means the uniform was removed by the linker, so we skip the
        // set entirely.
        if (outColorLoc_ >= 0) {
            glUniform4f(outColorLoc_,
                        out.r / 255.0f, out.g / 255.0f,
                        out.b / 255.0f, out.a / 255.0f);
        }
        if (outPosLoc < 0) continue;
        const std::size_t polyN = std::min(rec.airspace.polygon.size(),
            static_cast<std::size_t>(
                aviation::parser::kMaxAirspaceVertices));
        for (std::size_t i = 0; i < polyN; ++i) {
            const auto& v = rec.airspace.polygon[i];
            vertexBuf_[2 * i    ] = clipX(v.lon);
            vertexBuf_[2 * i + 1] = clipY(v.lat);
        }
        glVertexAttribPointer(static_cast<GLuint>(outPosLoc), 2,
                              GL_FLOAT, GL_FALSE, 0,
                              vertexBuf_.data());
        glEnableVertexAttribArray(static_cast<GLuint>(outPosLoc));
        glDrawArrays(GL_LINE_LOOP, 0, static_cast<GLsizei>(polyN));
    }
    if (outPosLoc >= 0) {
        glDisableVertexAttribArray(static_cast<GLuint>(outPosLoc));
    }
    return true;
#endif
}

#if !defined(AVIATION_HOST_BUILD)
float AirspaceRenderer::clipX(double lon) noexcept {
    return static_cast<float>((lon - kFrameMinLon) / kFrameLonSpan * 2.0 - 1.0);
}

float AirspaceRenderer::clipY(double lat) noexcept {
    return static_cast<float>((lat - kFrameMinLat) / kFrameLatSpan * 2.0 - 1.0);
}

bool AirspaceRenderer::ensureGlBuffers() noexcept {
    if (fillProg_ != 0u && outProg_ != 0u) {
        return true;
    }

    // Shader sources. The vertex shader passes (x, y) clip-space
    // coords through to gl_Position; drawFrame() pre-projects the
    // polygon's lat/lon into vertexBuf_. The fragment shader tints
    // with the per-airspace RGBA from the `u_color` uniform.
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
        // Uniform location is constant for the program's lifetime —
        // resolve once at link time and cache. -1 means "not present"
        // and is cached so the per-frame draw loop skips the set.
        fillColorLoc_ = glGetUniformLocation(fillProg_, "u_color");
    }
    if (outProg_ == 0u) {
        if (!compileProgram(kOutVertexSrc, kOutFragmentSrc, outProg_)) {
            return false;
        }
        outColorLoc_ = glGetUniformLocation(outProg_, "u_color");
    }
    return true;
}
#endif

} // namespace aviation::geo