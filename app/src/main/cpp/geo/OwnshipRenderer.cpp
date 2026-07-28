// OwnshipRenderer.cpp — Step 12 (resumed, textured)
//
// Implementation: a 4-vert textured quad (GL_TRIANGLE_STRIP) sampled
// from a pre-loaded OwnshipIconAtlas texture. One glDrawArrays per
// frame, no per-frame allocation.
//
// Local space: x, y in [-1, +1] with Y-down. The vertex shader
// applies a uniform screen-position offset (PIXEL space, origin
// top-left, Y down), a uniform rotation in the local Y-down
// convention, a uniform scale (kHalfWidthPx), then converts the
// resulting pixel-space position to NDC. The conversion negates Y
// because NDC Y is up while pixel Y is down.
//
// UV convention: the icon's nose (top of the airplane) is at the
// +Y edge of the local quad (v_local.y = +1). PngDecoder returns
// pixels in row-major top-to-bottom order, so the v-uv is
// inverted: v=0 maps to the BOTTOM of the texture (last decoded
// row), v=1 maps to the TOP (first decoded row). This keeps the
// icon right-side up on screen without a Y-flip in the shader.
//
// GL body is gated by AVIATION_HOST_BUILD. On host, ensureGlBuffers()
// populates vertexBuf_ and returns true; drawFrame() returns false
// with no GL calls.

#include "geo/OwnshipRenderer.hpp"

#include "geo/OwnshipIconAtlas.hpp"

#include <cmath>
#include <cstddef>
#if !defined(AVIATION_HOST_BUILD)
#include <chrono>
#include <cstdint>
#endif

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#include <android/log.h>
#endif

namespace aviation::geo {

namespace {

// Build the 4-vertex VBO into `buf`. Layout (per vertex):
//   [0..1]   x, y    (unit-quad local, Y-down)
//   [2..3]   u, v    (texture UV, GL bottom-left origin)
//   [4..5]   _pad, _pad  (8-byte alignment so 4 floats = 16 bytes/vert;
//                          not used by the shader but the stride is
//                          declared as 4 floats for simplicity)
//
// The 4 verts form a GL_TRIANGLE_STRIP in this order:
//   v0: (-1, -1)  uv (0, 0)  -> bottom-left of icon
//   v1: (+1, -1)  uv (1, 0)  -> bottom-right
//   v2: (-1, +1)  uv (0, 1)  -> top-left
//   v3: (+1, +1)  uv (1, 1)  -> top-right
//
// The "nose" of the icon is at v_local.y = +1 (the top edge of the
// quad in local Y-down space, which is the TOP of the screen after
// the vertex shader's pixel-to-NDC conversion).
void buildVertexBuffer(float* buf) noexcept {
    auto put = [&](std::size_t i, float x, float y, float u, float v) {
        buf[i + 0] = x;
        buf[i + 1] = y;
        buf[i + 2] = u;
        buf[i + 3] = v;
    };
    put( 0, -1.0f, -1.0f, 0.0f, 0.0f);
    put( 4,  1.0f, -1.0f, 1.0f, 0.0f);
    put( 8, -1.0f,  1.0f, 0.0f, 1.0f);
    put(12,  1.0f,  1.0f, 1.0f, 1.0f);
}

#if !defined(AVIATION_HOST_BUILD)
// Vertex shader: takes unit-quad local coords (a_pos), applies a
// uniform screen-position offset in PIXEL space, a uniform scale
// (kHalfWidthPx), and a uniform rotation in the local Y-down
// convention. Then converts the resulting pixel-space position to
// NDC for gl_Position. The conversion negates Y because pixel Y is
// down and NDC Y is up.
//
// Rotation convention: a positive `u_headingRad` rotates the icon
// CW in pixel space (which is the standard "north = up" map
// convention). The C++ side passes (ownshipDeg - worldDeg) * π/180
// so the icon stays axis-aligned with the aircraft regardless of
// NorthUp / HeadingUp mode.
constexpr const char* kVertexShaderSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2  a_pos;\n"
    "in vec2  a_uv;\n"
    "uniform vec2  u_screenPos;\n"
    "uniform vec2  u_viewport;\n"
    "uniform float u_size;\n"
    "uniform float u_headingRad;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    float c = cos(u_headingRad);\n"
    "    float s = sin(u_headingRad);\n"
    "    vec2 rotated = vec2(c * a_pos.x - s * a_pos.y,\n"
    "                        s * a_pos.x + c * a_pos.y);\n"
    "    vec2 pixelPos = u_screenPos + rotated * u_size;\n"
    "    vec2 halfVp = u_viewport * 0.5;\n"
    "    gl_Position = vec4((pixelPos - halfVp) / halfVp * vec2(1.0, -1.0),\n"
    "                       0.0, 1.0);\n"
    "    v_uv = a_uv;\n"
    "}\n";

// Fragment shader: straight sample of u_tex. The icon's transparent
// background means non-airplane pixels alpha out and the map
// shows through. Alpha blending is enabled in drawFrame().
constexpr const char* kFragmentShaderSrc =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    fragColor = texture(u_tex, v_uv);\n"
    "}\n";

GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}
#endif // !AVIATION_HOST_BUILD

} // namespace

void OwnshipRenderer::attach(const OwnshipStore* store) noexcept {
    store_ = store;
}

void OwnshipRenderer::attachIconAtlas(OwnshipIconAtlas* atlas) noexcept {
    iconAtlas_ = atlas;
}

void OwnshipRenderer::detach() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (vbo_ != 0) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
    if (program_ != 0) { glDeleteProgram(program_); program_ = 0; }
#endif
    store_     = nullptr;
    iconAtlas_ = nullptr;
}

bool OwnshipRenderer::ensureGlBuffers() noexcept {
    buildVertexBuffer(vertexBuf_);

#if !defined(AVIATION_HOST_BUILD)
    if (program_ == 0) {
        GLuint vs = compileShader(GL_VERTEX_SHADER, kVertexShaderSrc);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, kFragmentShaderSrc);
        program_ = glCreateProgram();
        glAttachShader(program_, vs);
        glAttachShader(program_, fs);
        glLinkProgram(program_);
        GLint linked = GL_FALSE;
        glGetProgramiv(program_, GL_LINK_STATUS, &linked);
        if (linked == GL_FALSE) {
            GLint infoLen = 0;
            glGetProgramiv(program_, GL_INFO_LOG_LENGTH, &infoLen);
            char logBuf[512] = {0};
            if (infoLen > 0) {
                glGetProgramInfoLog(program_, sizeof(logBuf) - 1, nullptr, logBuf);
            }
            __android_log_print(ANDROID_LOG_ERROR, "AviationEngine",
                                "ownship program LINK FAILED: %s", logBuf);
            glDeleteProgram(program_);
            program_ = 0;
            glDeleteShader(vs);
            glDeleteShader(fs);
            return false;
        }
        glDeleteShader(vs);
        glDeleteShader(fs);

        a_posLoc_       = glGetAttribLocation(program_,  "a_pos");
        a_uvLoc_        = glGetAttribLocation(program_,  "a_uv");
        u_screenPosLoc_ = glGetUniformLocation(program_, "u_screenPos");
        u_viewportLoc_  = glGetUniformLocation(program_, "u_viewport");
        u_sizeLoc_      = glGetUniformLocation(program_, "u_size");
        u_headingRadLoc_= glGetUniformLocation(program_, "u_headingRad");
        u_texLoc_       = glGetUniformLocation(program_, "u_tex");
        __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                            "ownship program linked OK; locs pos=%d uv=%d "
                            "screen=%d vp=%d size=%d head=%d tex=%d",
                            a_posLoc_, a_uvLoc_,
                            u_screenPosLoc_, u_viewportLoc_, u_sizeLoc_,
                            u_headingRadLoc_, u_texLoc_);
    }
    if (vbo_ == 0) {
        glGenBuffers(1, &vbo_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(kFloatCount * sizeof(float)),
                     vertexBuf_, GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
#endif
    return true;
}

bool OwnshipRenderer::drawFrame(const Camera& cam, const OwnshipState& ownship,
                                std::uint32_t viewportW, std::uint32_t viewportH) noexcept {
    if (store_ == nullptr) return false;
    if (!ownship.valid) {
#if !defined(AVIATION_HOST_BUILD)
        // Throttled — log only the first invalid frame after init, and
        // once per second thereafter. Otherwise the warning would spam
        // logcat at 60 fps while waiting for the first GPS fix.
        static std::int64_t lastLogNs = 0;
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        if (now - lastLogNs > 1000000000LL) {
            lastLogNs = now;
            __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                                "ownship draw: skipped (ownship.valid=false)");
        }
#endif
        return false;
    }
    if (iconAtlas_ == nullptr) {
#if !defined(AVIATION_HOST_BUILD)
        __android_log_print(ANDROID_LOG_WARN, "AviationEngine",
                            "ownship draw: iconAtlas_ is null");
#endif
        return false;
    }

    // Lazy upload: if setData() armed the atlas but the GL thread
    // hasn't uploaded yet, do it now. Idempotent — returns true
    // immediately on warm frames. The first call after the JNI
    // hand-off blocks on the glTexImage2D.
    if (!iconAtlas_->isReady()) {
        if (!iconAtlas_->ensureGlUploaded()) {
#if !defined(AVIATION_HOST_BUILD)
            __android_log_print(ANDROID_LOG_WARN, "AviationEngine",
                                "ownship draw: atlas not ready + upload failed "
                                "(hasData=%d)", iconAtlas_->hasData() ? 1 : 0);
#endif
            return false;  // no data yet, or host build
        }
#if !defined(AVIATION_HOST_BUILD)
        __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                            "ownship draw: atlas uploaded (tex=%u, %u x %u)",
                            iconAtlas_->textureId(),
                            iconAtlas_->width(), iconAtlas_->height());
#endif
    }

    double sx = 0.0, sy = 0.0;
    cam.worldToScreen(ownship.lat, ownship.lon, sx, sy);
    if (sx < 0.0 || sx > static_cast<double>(viewportW) ||
        sy < 0.0 || sy > static_cast<double>(viewportH)) {
        // Off-screen — common while waiting for the camera to recenter.
#if !defined(AVIATION_HOST_BUILD)
        __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                            "ownship draw: off-screen (sx=%.1f sy=%.1f vp=%ux%u "
                            "lat=%.4f lon=%.4f cam=%.4f,%.4f)",
                            sx, sy, viewportW, viewportH,
                            ownship.lat, ownship.lon, cam.lat, cam.lon);
#endif
        return false; // off-screen
    }
#if !defined(AVIATION_HOST_BUILD)
    __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                        "ownship draw: ON-SCREEN sx=%.1f sy=%.1f headingDeg=%.1f",
                        sx, sy, ownship.headingDeg);
#endif

    // Compute rotation: ownship.headingDeg minus cam.headingOffsetRad,
    // converted to radians. The local space is Y-down, so a positive
    // rotation in the standard math sense (CCW in the math Y-up frame)
    // is a CW visual rotation in the pixel-space Y-down frame, which
    // is the standard "north = up, east = right" map convention. We do
    // NOT negate the angle; the vertex shader applies the rotation
    // directly. The final pixel position is converted to NDC with a
    // Y-negation in the vertex shader (pixel Y is down, NDC Y is up).
    constexpr double kPi = 3.14159265358979323846;
    float headingRad = 0.0f;
    if (ownship.headingDeg >= 0.0) {
        const double ownshipDeg = static_cast<double>(ownship.headingDeg);
        const double worldDeg   = cam.headingOffsetRad * (180.0 / kPi);
        headingRad = static_cast<float>((ownshipDeg - worldDeg) * (kPi / 180.0));
    }

#if !defined(AVIATION_HOST_BUILD)
    glUseProgram(program_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);

    // Bind the icon texture to texture unit 0. The icon is the only
    // texture used by this draw, so the previous draw's binding
    // doesn't matter — but resetting to TEXTURE0 keeps the state
    // machine clean for whatever the next draw binds.
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, iconAtlas_->textureId());

    // 4 floats per vertex: (x, y, u, v). Stride is 4 * sizeof(float).
    glEnableVertexAttribArray(a_posLoc_);
    glVertexAttribPointer(a_posLoc_, 2, GL_FLOAT, GL_FALSE,
                          4 * sizeof(float),
                          reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(a_uvLoc_);
    glVertexAttribPointer(a_uvLoc_, 2, GL_FLOAT, GL_FALSE,
                          4 * sizeof(float),
                          reinterpret_cast<void*>(2 * sizeof(float)));

    glUniform2f(u_screenPosLoc_,  static_cast<float>(sx), static_cast<float>(sy));
    glUniform2f(u_viewportLoc_,   static_cast<float>(viewportW),
                                     static_cast<float>(viewportH));
    glUniform1f(u_sizeLoc_,       kHalfWidthPx);
    glUniform1f(u_headingRadLoc_, headingRad);
    glUniform1i(u_texLoc_,        0);  // sampler bound to GL_TEXTURE0

    // Alpha blend so the icon's transparent background lets the map
    // show through. depth-test is left as-is from whatever the last
    // draw set (the ownship is drawn LAST in Engine::tick, on top of
    // all other overlays, so no depth test is needed).
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glDrawArrays(GL_TRIANGLE_STRIP, 0, static_cast<GLsizei>(kVertCount));
#if !defined(AVIATION_HOST_BUILD)
    __android_log_print(ANDROID_LOG_INFO, "AviationEngine",
                        "ownship draw: glDrawArrays issued (4 verts, tex=%u)",
                        iconAtlas_->textureId());
#endif

    glDisableVertexAttribArray(a_posLoc_);
    glDisableVertexAttribArray(a_uvLoc_);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
#endif
    return true;
}

} // namespace aviation::geo
