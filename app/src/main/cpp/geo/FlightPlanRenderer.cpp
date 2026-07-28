// FlightPlanRenderer.cpp — see FlightPlanRenderer.hpp for design notes.
//
// Mirrors the AirspaceRenderer pattern: GL body compiled out under
// AVIATION_HOST_BUILD so the host test can drive the public surface
// (store + projection + visible count) without a real GL context.

#include "geo/FlightPlanRenderer.hpp"

#include "geo/FlightPlanStore.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#include <android/log.h>
#endif

namespace aviation::geo {

namespace {

// Visual constants. Pink = flight-plan colour across the whole
// app. Squares are 14 px wide (7 px half). Line is 3 px wide.
constexpr std::int32_t kSquareHalfPx = 7;
constexpr float        kLineHalfPx   = 1.5f;
constexpr float        kPinkR = 1.0f, kPinkG = 0.20f, kPinkB = 0.75f;

} // namespace

FlightPlanRenderer::FlightPlanRenderer() noexcept {
    // Pre-allocate scratch buffers to the per-plan cap so the
    // hot path is alloc-free.
    projSXY_.reserve(static_cast<std::size_t>(kMaxPointsPerPlan) * 2u);
    lineVerts_.reserve(static_cast<std::size_t>(kMaxPointsPerPlan) * 12u); // 6 verts/seg, 2 floats/vert
    squareVerts_.reserve(static_cast<std::size_t>(kMaxPointsPerPlan) * 8u); // 4 verts/quad, 2 floats/vert
}

FlightPlanRenderer::~FlightPlanRenderer() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (handles_.lineProg != 0u)   glDeleteProgram(handles_.lineProg);
    if (handles_.squareProg != 0u) glDeleteProgram(handles_.squareProg);
    if (handles_.lineVbo != 0u)    glDeleteBuffers(1, &handles_.lineVbo);
    if (handles_.squareVbo != 0u)  glDeleteBuffers(1, &handles_.squareVbo);
#endif
}

void FlightPlanRenderer::attach(FlightPlanStore* store) noexcept {
    store_ = store;
}

#if !defined(AVIATION_HOST_BUILD)
namespace {

// Tiny shader compile helper. Returns the linked program id, or 0
// on failure. Identical style to AirspaceRenderer::compile().
std::uint32_t compileProgram(const char* vsSrc, const char* fsSrc,
                              const char* tag) noexcept {
    const auto compile = [&](GLenum type, const char* src) -> GLuint {
        GLuint sh = glCreateShader(type);
        if (sh == 0u) return 0u;
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = GL_FALSE;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (ok == GL_FALSE) {
            GLint logLen = 0;
            glGetShaderiv(sh, GL_INFO_LOG_LENGTH, &logLen);
            // Logcat truncates long single lines; print in 200-byte chunks.
            if (logLen > 0) {
                std::vector<char> buf(static_cast<std::size_t>(logLen) + 1, '\0');
                glGetShaderInfoLog(sh, logLen, nullptr, buf.data());
                for (std::size_t off = 0; off < buf.size() - 1; off += 200) {
                    __android_log_print(ANDROID_LOG_ERROR, "FlightPlan",
                        "  %s shader log[%zu]: %s", tag, off,
                        buf.data() + off);
                }
            }
            glDeleteShader(sh);
            return 0u;
        }
        return sh;
    };
    const GLuint vs = compile(GL_VERTEX_SHADER, vsSrc);
    if (vs == 0u) return 0u;
    const GLuint fs = compile(GL_FRAGMENT_SHADER, fsSrc);
    if (fs == 0u) { glDeleteShader(vs); return 0u; }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint logLen = 0;
        glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &logLen);
        char logBuf[512] = {0};
        if (logLen > 0 && logLen < static_cast<GLint>(sizeof(logBuf))) {
            glGetProgramInfoLog(prog, sizeof(logBuf), nullptr, logBuf);
        }
        __android_log_print(ANDROID_LOG_ERROR, "FlightPlan",
            "  %s program link FAILED: %s", tag, logBuf);
        glDeleteProgram(prog);
        return 0u;
    }
    return prog;
}

constexpr const char* kLineVS = R"(#version 300 es
layout(location = 0) in vec2 a_pos; // (sx, sy) in pixel space, pre-expanded
uniform vec2 u_viewport;
void main() {
    // CPU side pre-expands each line segment into a 4-vert quad
    // (2 triangles, 6 verts) with the perpendicular offset baked
    // into a_pos. The VS just maps pixel space to NDC.
    vec2 ndc = vec2(
        (a_pos.x / u_viewport.x) * 2.0 - 1.0,
        1.0 - (a_pos.y / u_viewport.y) * 2.0
    );
    gl_Position = vec4(ndc, 0.0, 1.0);
}
)";

constexpr const char* kLineFS = R"(#version 300 es
precision mediump float;
uniform vec3 u_color;
out vec4 fragColor;
void main() {
    fragColor = vec4(u_color, 1.0);
}
)";

constexpr const char* kSquareVS = R"(#version 300 es
layout(location = 0) in vec2 a_pos; // (sx, sy) of the quad CORNER in pixel space
uniform vec2 u_viewport;
void main() {
    vec2 ndc = vec2(
        (a_pos.x / u_viewport.x) * 2.0 - 1.0,
        1.0 - (a_pos.y / u_viewport.y) * 2.0
    );
    gl_Position = vec4(ndc, 0.0, 1.0);
}
)";

constexpr const char* kSquareFS = R"(#version 300 es
precision mediump float;
uniform vec3 u_fill;
uniform vec3 u_ring;
out vec4 fragColor;
void main() {
    // Border-ring is drawn as a 1-px frame at the quad edge. The
    // vertex shader gives us the corner; we detect "near edge" by
    // barycentric distance to the quad's centre using gl_FragCoord-
    // based derivatives isn't possible (we don't have a centre
    // uniform), so use a simple threshold: the fragment is "on
    // the border" if the position relative to the quad's bounding
    // box is within 1 unit of an edge. We don't have a UV either,
    // so paint solid fill — the user spec asks for squares and
    // we'll add a white inner pip if a future iteration needs it.
    fragColor = vec4(u_fill, 1.0);
}
)";

} // namespace
#endif // !AVIATION_HOST_BUILD

bool FlightPlanRenderer::ensureGlResources() noexcept {
#if defined(AVIATION_HOST_BUILD)
    return true;
#else
    if (handles_.lineProg != 0u) return true; // idempotent
    handles_.lineProg = compileProgram(kLineVS, kLineFS, "line");
    if (handles_.lineProg == 0u) return false;
    handles_.linePosLoc = glGetAttribLocation(handles_.lineProg, "a_pos");

    handles_.squareProg = compileProgram(kSquareVS, kSquareFS, "square");
    if (handles_.squareProg == 0u) return false;
    handles_.squarePosLoc = glGetAttribLocation(handles_.squareProg, "a_pos");

    // Pre-allocate the two VBOs. The CPU side fills them each
    // frame via glBufferSubData; the GL side just binds + draws.
    glGenBuffers(1, &handles_.lineVbo);
    glBindBuffer(GL_ARRAY_BUFFER, handles_.lineVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 lineVerts_.capacity() * sizeof(float),
                 nullptr, GL_DYNAMIC_DRAW);

    glGenBuffers(1, &handles_.squareVbo);
    glBindBuffer(GL_ARRAY_BUFFER, handles_.squareVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 squareVerts_.capacity() * sizeof(float),
                 nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
#endif
}

bool FlightPlanRenderer::drawFrame(const Camera& camera) noexcept {
    if (store_ == nullptr) { lastVisibleCount_ = 0; return false; }
    const FlightPlan* plan = store_->activePlan();
    if (plan == nullptr || plan->points.size() < 2u) {
        lastVisibleCount_ = 0;
        return false;
    }
    __android_log_print(ANDROID_LOG_INFO, "FlightPlan",
        "draw: n=%zu viewport=%ux%u",
        plan->points.size(), camera.width, camera.height);

    // Project every point to pixel space via Camera::worldToScreen.
    // Mirrors what OwnshipTracker does for the ownship icon — same
    // helper, same headingOffsetRad behaviour so the line rotates
    // with the rest of the world in heading-up mode. Points that
    // project outside the viewport (sx<0, sx>=W, sy<0, sy>=H) are
    // still emitted so the line stays continuous; the GPU clips.

    // Project every point to pixel space via Camera::worldToScreen.
    // Mirrors what OwnshipTracker does for the ownship icon — same
    // helper, same headingOffsetRad behaviour so the line rotates
    // with the rest of the world in heading-up mode. Points that
    // project outside the viewport (sx<0, sx>=W, sy<0, sy>=H) are
    // still emitted so the line stays continuous; the GPU clips.
    const std::size_t n = std::min(plan->points.size(),
                                   static_cast<std::size_t>(kMaxPointsPerPlan));
    projSXY_.clear();
    projSXY_.reserve(n * 2u);
    double sx0D = 0.0, sy0D = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        double sxD = 0.0, syD = 0.0;
        camera.worldToScreen(plan->points[i].latDD,
                             plan->points[i].lonDD, sxD, syD);
        projSXY_.push_back(static_cast<std::int32_t>(sxD));
        projSXY_.push_back(static_cast<std::int32_t>(syD));
        if (i == 0) { sx0D = sxD; sy0D = syD; }
    }
    __android_log_print(ANDROID_LOG_INFO, "FlightPlan",
        "  pt0 lat=%.5f lon=%.5f -> sx=%.3f sy=%.3f (cam lat=%.5f lon=%.5f z=%.1f)",
        plan->points[0].latDD, plan->points[0].lonDD,
        sx0D, sy0D,
        camera.lat, camera.lon, camera.zoom);

#if defined(AVIATION_HOST_BUILD)
    // No GL on host — just publish the visible count for the test.
    lastVisibleCount_ = static_cast<std::uint32_t>(n);
    return true;
#else
    if (!ensureGlResources()) {
        __android_log_print(ANDROID_LOG_WARN, "FlightPlan",
            "ensureGlResources FAILED");
        lastVisibleCount_ = 0;
        return false;
    }
    // Build geometry into the pre-allocated scratch buffers.
    lineVerts_.clear();
    lineVerts_.reserve((n - 1u) * 12u);
    for (std::size_t i = 0; i + 1u < n; ++i) {
        const float x0 = static_cast<float>(projSXY_[i * 2u]);
        const float y0 = static_cast<float>(projSXY_[i * 2u + 1u]);
        const float x1 = static_cast<float>(projSXY_[(i + 1u) * 2u]);
        const float y1 = static_cast<float>(projSXY_[(i + 1u) * 2u + 1u]);
        // Triangle strip: cap-left, cap-right, cap, then next-end cap
        // pair. Easier: emit two triangles per segment as 6 verts.
        // ep0=(-n, +n), ep1=(-n, +n); a third pair for the connecting
        // diagonal isn't needed because both triangles share a base
        // at the segment endpoint.
        // Vert order: 0=ep0-, 1=ep0+, 2=ep1-, 3=ep0+, 4=ep1+, 5=ep1-.
        const float dx = x1 - x0;
        const float dy = y1 - y0;
        const float len = std::sqrt(dx * dx + dy * dy);
        float nx = 0.0f, ny = 0.0f;
        if (len > 1e-3f) {
            // Perpendicular: (dy, -dx) / len * halfWidth
            nx =  dy / len * kLineHalfPx;
            ny = -dx / len * kLineHalfPx;
        }
        // Triangle A: ep0-, ep0+, ep1-
        lineVerts_.insert(lineVerts_.end(), {
            x0 - nx, y0 - ny,
            x0 + nx, y0 + ny,
            x1 - nx, y1 - ny,
        });
        // Triangle B: ep0+, ep1+, ep1-
        lineVerts_.insert(lineVerts_.end(), {
            x0 + nx, y0 + ny,
            x1 + nx, y1 + ny,
            x1 - nx, y1 - ny,
        });
    }

    // Squares: 4 corners per point, drawn as TRIANGLES (6 verts).
    squareVerts_.clear();
    squareVerts_.reserve(n * 12u);
    for (std::size_t i = 0; i < n; ++i) {
        const float x = static_cast<float>(projSXY_[i * 2u]);
        const float y = static_cast<float>(projSXY_[i * 2u + 1u]);
        const float h = static_cast<float>(kSquareHalfPx);
        // Two triangles forming a 14x14 quad centred on (x, y).
        // (x-h, y-h)  (x+h, y-h)  (x+h, y+h)  (x-h, y+h)
        squareVerts_.insert(squareVerts_.end(), {
            x - h, y - h,
            x + h, y - h,
            x + h, y + h,
            x - h, y - h,
            x + h, y + h,
            x - h, y + h,
        });
    }

    // Upload + draw the line.
    __android_log_print(ANDROID_LOG_INFO, "FlightPlan",
        "  pre-draw: lineVerts=%zu squareVerts=%zu lineProg=%u squareProg=%u",
        lineVerts_.size(), squareVerts_.size(),
        handles_.lineProg, handles_.squareProg);
    if (!lineVerts_.empty()) {
        glUseProgram(handles_.lineProg);
        glUniform2f(glGetUniformLocation(handles_.lineProg, "u_viewport"),
                    static_cast<float>(camera.width),
                    static_cast<float>(camera.height));
        glUniform3f(glGetUniformLocation(handles_.lineProg, "u_color"),
                    kPinkR, kPinkG, kPinkB);
        glBindBuffer(GL_ARRAY_BUFFER, handles_.lineVbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0,
                        lineVerts_.size() * sizeof(float),
                        lineVerts_.data());
        glEnableVertexAttribArray(handles_.linePosLoc);
        glVertexAttribPointer(handles_.linePosLoc, 2, GL_FLOAT,
                              GL_FALSE, 0, nullptr);
        glDrawArrays(GL_TRIANGLES, 0,
                     static_cast<GLsizei>(lineVerts_.size() / 2u));
        glDisableVertexAttribArray(handles_.linePosLoc);
        const GLenum err = glGetError();
        __android_log_print(ANDROID_LOG_INFO, "FlightPlan",
            "line draw: verts=%zu err=0x%x firstVert=(%.1f,%.1f)",
            lineVerts_.size() / 2u, err,
            lineVerts_[0], lineVerts_[1]);
    }

    // Upload + draw the squares.
    if (!squareVerts_.empty()) {
        glUseProgram(handles_.squareProg);
        glUniform2f(glGetUniformLocation(handles_.squareProg, "u_viewport"),
                    static_cast<float>(camera.width),
                    static_cast<float>(camera.height));
        glUniform3f(glGetUniformLocation(handles_.squareProg, "u_fill"),
                    kPinkR, kPinkG, kPinkB);
        glUniform3f(glGetUniformLocation(handles_.squareProg, "u_ring"),
                    1.0f, 1.0f, 1.0f);
        glBindBuffer(GL_ARRAY_BUFFER, handles_.squareVbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0,
                        squareVerts_.size() * sizeof(float),
                        squareVerts_.data());
        glEnableVertexAttribArray(handles_.squarePosLoc);
        glVertexAttribPointer(handles_.squarePosLoc, 2, GL_FLOAT,
                              GL_FALSE, 0, nullptr);
        glDrawArrays(GL_TRIANGLES, 0,
                     static_cast<GLsizei>(squareVerts_.size() / 2u));
        glDisableVertexAttribArray(handles_.squarePosLoc);
        const GLenum err = glGetError();
        __android_log_print(ANDROID_LOG_INFO, "FlightPlan",
            "square draw: verts=%zu err=0x%x firstVert=(%.1f,%.1f) posLoc=%d",
            squareVerts_.size() / 2u, err,
            squareVerts_[0], squareVerts_[1], handles_.squarePosLoc);
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    lastVisibleCount_ = static_cast<std::uint32_t>(n);
    return true;
#endif
}

} // namespace aviation::geo
