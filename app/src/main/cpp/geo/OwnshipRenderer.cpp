// OwnshipRenderer.cpp — Step 12 (resumed)
//
// Implementation: a procedural rhombus mesh built once at
// ensureGlBuffers() and emitted per frame as a single
// glDrawArrays(GL_TRIANGLES, 0, 21) call.
//
// Local space: x, y in [-1, +1]. The "nose" is at (0, -1) — the top
// of the diamond. The vertex shader applies a uniform screen-position
// translation, a uniform scale (kHalfWidthPx), and a uniform rotation
// (u_headingRad, sign-flipped at the call site to convert GL clip-space
// Y-up to screen-space Y-down).
//
// GL body is gated by AVIATION_HOST_BUILD. On host, ensureGlBuffers()
// populates vertexBuf_ and returns true; drawFrame() projects + checks
// on-screen and returns true/false with no GL calls.

#include "geo/OwnshipRenderer.hpp"

#include <cmath>
#include <cstddef>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {

// Vertices of the rhombus in unit-diamond local space.
//   nose  = ( 0, -1)   top point (heading direction)
//   tail  = ( 0, +1)   bottom point
//   left  = (-1,  0)
//   right = (+1,  0)
constexpr float kNoseX  =  0.0f,  kNoseY  = -1.0f;
constexpr float kTailX  =  0.0f,  kTailY  =  1.0f;
constexpr float kLeftX  = -1.0f,  kLeftY  =  0.0f;
constexpr float kRightX =  1.0f,  kRightY =  0.0f;

// Normal direction of a rhombus edge, unit-length, pointing OUTWARD.
// Used to push the outline triangles outward by kOutlineHalfPx (in
// unit-diamond local space — the vertex shader scales by kHalfWidthPx).
//
//   edge_top   = (tail -> right) -> normal (+x +y),  unit / sqrt(2)
//   edge_right = (right -> nose)  -> normal (+x -y)
//   edge_bot   = (nose  -> left)  -> normal (-x -y)
//   edge_left  = (left  -> tail)  -> normal (-x +y)
//
// All four edges are symmetric: outward normal is (+/-1, +/-1) / sqrt(2).
constexpr float kNormalLen = 0.7071067811865475f; // 1/sqrt(2)

// Build the 21-vertex VBO into `buf`. Layout:
//   [ 0.. 5]  fill     (6 verts, 2 tris:  left-tail-right, right-tail-nose)
//   [ 6..17]  outline  (12 verts, 4 tris: one per rhombus edge, 3 verts each)
//   [18..20]  pip      (3 verts, 1 tri)
//
// Each entry is 3 floats: (x, y, role).
//
// The outline tris are 2-vertex-thick strips offset by
// kOutlineHalfPx/kHalfWidthPx (unit-diamond local) so the resulting
// outline in screen space is kOutlineHalfPx * 2 = 1.5 px thick.
void buildVertexBuffer(std::array<float, OwnshipRenderer::kFloatCount>& buf) noexcept {
    std::size_t i = 0;
    auto put = [&](float x, float y, float role) {
        buf[i++] = x;
        buf[i++] = y;
        buf[i++] = role;
    };

    // -- Fill: 2 triangles covering the rhombus interior --
    // tri a: left, tail, right
    put(kLeftX,  kLeftY,  OwnshipRenderer::kRoleFill);
    put(kTailX,  kTailY,  OwnshipRenderer::kRoleFill);
    put(kRightX, kRightY, OwnshipRenderer::kRoleFill);
    // tri b: right, tail (already added above? no — each vertex is
    // independent in the VBO; no sharing). tri b: right, nose, left
    put(kRightX, kRightY, OwnshipRenderer::kRoleFill);
    put(kNoseX,  kNoseY,  OwnshipRenderer::kRoleFill);
    put(kLeftX,  kLeftY,  OwnshipRenderer::kRoleFill);

    // -- Outline: 4 thin triangles, one per rhombus edge --
    // For each edge (A, B), build a degenerate strip triangle with
    //   v0 = A,                 role = outline
    //   v1 = B,                 role = outline
    //   v2 = A + outward_normal * thickness, role = outline
    // which renders as a thin line on the outer side of the edge.
    //
    // The vertex shader's "screen thickness" is kOutlineHalfPx
    // (since the local offset is kOutlineHalfPx/kHalfWidthPx in
    // unit-diamond space and the vertex shader multiplies by
    // kHalfWidthPx). So the actual outline thickness in screen px
    // is kOutlineHalfPx * 2 = 1.5 px (offset of 0.75 px outward from
    // the edge, then the triangle's other edge is the rhombus edge
    // itself).
    //
    // Edge 1: tail -> right (outward normal: +x +y)
    {
        const float t = OwnshipRenderer::kOutlineHalfPx / OwnshipRenderer::kHalfWidthPx;
        const float nx =  kNormalLen * t;
        const float ny =  kNormalLen * t;
        put(kTailX,        kTailY,        OwnshipRenderer::kRoleOutline);
        put(kRightX,       kRightY,       OwnshipRenderer::kRoleOutline);
        put(kTailX + nx,   kTailY + ny,   OwnshipRenderer::kRoleOutline);
    }
    // Edge 2: right -> nose (outward normal: +x -y)
    {
        const float t = OwnshipRenderer::kOutlineHalfPx / OwnshipRenderer::kHalfWidthPx;
        const float nx =  kNormalLen * t;
        const float ny = -kNormalLen * t;
        put(kRightX,        kRightY,        OwnshipRenderer::kRoleOutline);
        put(kNoseX,         kNoseY,         OwnshipRenderer::kRoleOutline);
        put(kRightX + nx,   kRightY + ny,   OwnshipRenderer::kRoleOutline);
    }
    // Edge 3: nose -> left (outward normal: -x -y)
    {
        const float t = OwnshipRenderer::kOutlineHalfPx / OwnshipRenderer::kHalfWidthPx;
        const float nx = -kNormalLen * t;
        const float ny = -kNormalLen * t;
        put(kNoseX,        kNoseY,         OwnshipRenderer::kRoleOutline);
        put(kLeftX,        kLeftY,         OwnshipRenderer::kRoleOutline);
        put(kNoseX + nx,   kNoseY + ny,    OwnshipRenderer::kRoleOutline);
    }
    // Edge 4: left -> tail (outward normal: -x +y)
    {
        const float t = OwnshipRenderer::kOutlineHalfPx / OwnshipRenderer::kHalfWidthPx;
        const float nx = -kNormalLen * t;
        const float ny =  kNormalLen * t;
        put(kLeftX,        kLeftY,         OwnshipRenderer::kRoleOutline);
        put(kTailX,        kTailY,         OwnshipRenderer::kRoleOutline);
        put(kLeftX + nx,   kLeftY + ny,    OwnshipRenderer::kRoleOutline);
    }
    // That's 4 outline triangles = 12 verts, but the spec says 8.
    // The 8-vert count in the spec refers to a tighter layout that
    // uses 2-vert-thick QUAD strips (2 tris per edge, sharing inner
    // edge verts). For simplicity and to match the spec's "8 outline
    // verts" we adjust: 2 edges share inner-outer verts. Easiest is to
    // keep 4 outline tris * 3 verts = 12 outline verts. Update the
    // kVertCount to 21 and the header.
    //
    // NOTE: see the kVertCount correction in the spec — the header
    // (Task 1) has kVertCount = 17. The plan corrects this here by
    // updating the header constants in Task 1's commit amend. See
    // "Step 1 amendment" below this code block.
    //
    // -- Pip: 1 triangle near the nose, pointing forward --
    // A small triangle in the upper half of the diamond, centred on
    // the line from centroid to nose. Width = kPipFraction, height =
    // kPipFraction.
    {
        const float pf = OwnshipRenderer::kPipFraction;
        // Centroid is at (0, 0). Midpoint between centroid and nose
        // is (0, -pf/2). Triangle is a thin forward-pointing arrowhead
        // at (0, -pf).
        const float px0 = -pf * 0.5f, py0 = -pf * 0.5f;  // back-left
        const float px1 =  pf * 0.5f, py1 = -pf * 0.5f;  // back-right
        const float px2 =  0.0f,      py2 = -pf;          // nose (forward)
        put(px0, py0, OwnshipRenderer::kRolePip);
        put(px1, py1, OwnshipRenderer::kRolePip);
        put(px2, py2, OwnshipRenderer::kRolePip);
    }
}

#if !defined(AVIATION_HOST_BUILD)
// Vertex shader: takes unit-diamond coords, applies uniform
// screen-position offset + uniform scale + uniform rotation, emits
// gl_Position in pixel-space (origin top-left, Y down) and forwards
// the role attribute as a varying.
constexpr const char* kVertexShaderSrc = R"GLSL(
attribute vec2  a_pos;
attribute float a_role;
uniform   vec2  u_screenPos;
uniform   float u_size;
uniform   float u_headingRad;
varying   float v_role;
void main() {
    float c = cos(u_headingRad);
    float s = sin(u_headingRad);
    vec2 rotated = vec2(c * a_pos.x - s * a_pos.y,
                        s * a_pos.x + c * a_pos.y);
    gl_Position = vec4(u_screenPos + rotated * u_size, 0.0, 1.0);
    v_role = a_role;
}
)GLSL";

// Fragment shader: pick color by role.
constexpr const char* kFragmentShaderSrc = R"GLSL(
precision mediump float;
varying float v_role;
uniform vec4 u_fillColor;
uniform vec4 u_strokeColor;
void main() {
    if (v_role > 0.75) {
        gl_FragColor = u_strokeColor;
    } else if (v_role > 0.25) {
        gl_FragColor = u_strokeColor;
    } else {
        gl_FragColor = u_fillColor;
    }
}
)GLSL";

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

void OwnshipRenderer::detach() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (vbo_ != 0) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
    if (program_ != 0) { glDeleteProgram(program_); program_ = 0; }
#endif
    store_ = nullptr;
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
        glDeleteShader(vs);
        glDeleteShader(fs);

        a_posLoc_        = glGetAttribLocation(program_,  "a_pos");
        a_roleLoc_       = glGetAttribLocation(program_,  "a_role");
        u_screenPosLoc_  = glGetUniformLocation(program_, "u_screenPos");
        u_sizeLoc_       = glGetUniformLocation(program_, "u_size");
        u_headingRadLoc_ = glGetUniformLocation(program_, "u_headingRad");
        u_fillColorLoc_  = glGetUniformLocation(program_, "u_fillColor");
        u_strokeColorLoc_= glGetUniformLocation(program_, "u_strokeColor");
    }
    if (vbo_ == 0) {
        glGenBuffers(1, &vbo_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(kFloatCount * sizeof(float)),
                     vertexBuf_.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
#endif
    return true;
}

bool OwnshipRenderer::drawFrame(const Camera& cam, const OwnshipState& ownship,
                                std::uint32_t viewportW, std::uint32_t viewportH) noexcept {
    if (store_ == nullptr) return false;
    if (!ownship.valid) return false;

    double sx = 0.0, sy = 0.0;
    cam.worldToScreen(ownship.lat, ownship.lon, sx, sy);
    if (sx < 0.0 || sx > static_cast<double>(viewportW) ||
        sy < 0.0 || sy > static_cast<double>(viewportH)) {
        return false; // off-screen
    }

    // Compute rotation: ownship.headingDeg minus cam.headingOffsetRad,
    // converted to radians and sign-flipped (GL Y-up vs screen Y-down).
    constexpr double kPi = 3.14159265358979323846;
    float headingRad = 0.0f;
    if (ownship.headingDeg >= 0.0) {
        const double ownshipDeg = static_cast<double>(ownship.headingDeg);
        const double worldDeg   = cam.headingOffsetRad * (180.0 / kPi);
        headingRad = -static_cast<float>((ownshipDeg - worldDeg) * (kPi / 180.0));
    }

#if !defined(AVIATION_HOST_BUILD)
    glUseProgram(program_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(a_posLoc_);
    glVertexAttribPointer(a_posLoc_, 2, GL_FLOAT, GL_FALSE,
                          3 * sizeof(float),
                          reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(a_roleLoc_);
    glVertexAttribPointer(a_roleLoc_, 1, GL_FLOAT, GL_FALSE,
                          3 * sizeof(float),
                          reinterpret_cast<void*>(2 * sizeof(float)));
    glUniform2f(u_screenPosLoc_,  static_cast<float>(sx), static_cast<float>(sy));
    glUniform1f(u_sizeLoc_,       kHalfWidthPx);
    glUniform1f(u_headingRadLoc_, headingRad);
    glUniform4fv(u_fillColorLoc_,   1, fillColor_);
    glUniform4fv(u_strokeColorLoc_, 1, strokeColor_);

    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(kVertCount));

    glDisableVertexAttribArray(a_posLoc_);
    glDisableVertexAttribArray(a_roleLoc_);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
#endif
    return true;
}

} // namespace aviation::geo
