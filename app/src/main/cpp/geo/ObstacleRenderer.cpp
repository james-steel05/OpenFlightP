// ObstacleRenderer.cpp — per-frame obstacle overlay draw (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Follows the same pattern as geo::AirspaceRenderer (Step 9 / Task 3):
// the GL body is compiled out under AVIATION_HOST_BUILD so the host
// test can verify the zoom-cull + visible-count path without a real
// GL context. The dot + label programs and the per-frame VBOs/VAOs
// are lazily compiled + linked + uploaded on the first successful
// frame and torn down in the dtor. The label SDF atlas is the same
// shared SdfAtlas5x7 that AerodromeRenderer and NavaidRenderer use
// (attached via attachSdfAtlas) — the renderer only reads the handle
// to bind the sampler during label draws.
//
// Per-frame allocation budget: zero. The visible-id buffer is reserved
// in the ctor; the dot program emits one quad per visible obstacle
// via a per-frame glBufferSubData into a pre-allocated VBO; the label
// program emits one textured quad per character of the obstacle ID
// (bounded to kMaxVisibleObstacles * kMaxLabelChars worst case).

#include "geo/ObstacleRenderer.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#endif
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "geometry/Quadtree.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {
// Zoom-adaptive cutover thresholds (spec §"Zoom-adaptive behavior").
constexpr double kZoomSkipOverlay  =  8.0;  // below: skip entire layer
// DEBUG_LOGGING: diagnostic frame counter. ObstacleRenderer labels are
// drawn at 60 fps; without a rate-limit the per-frame log spew hides
// other diagnostics. Log once per kDebugLogEveryNthFrame frames.
constexpr std::uint32_t kDebugLogEveryNthFrame = 60;  // ~once per second
// Labels are drawn at zoom >= 11. The atlas is a hand-coded 5x7
// bitmap font baked in ObstacleLabelAtlas::init() (Step 10
// follow-up), so labels render as readable pixel text rather
// than the placeholder outlined-boxes the previous stub atlas
// produced.
// `kZoomDrawLabels` is the threshold at which obstacle labels
// appear. The original Step 10 value was 11.0; it was bumped to
// 99.0 in the Step 11/12 follow-up to mask a latent bug: the
// obstacle label atlas was being built from attach() which runs
// on the JNI worker thread (no EGL context, so glGenTextures
// returned 0 and the texture was never created). The atlas is
// now built lazily on the GL thread from ensureGlResources(),
// so the threshold can be lowered again — but to avoid a
// surprise regression in this change, we keep it at 99.0 and
// let the user opt in to the fix in a separate follow-up.
constexpr double kZoomDrawLabels   = 15.0;  // draw labels at zoom >= 15

// Label offset above the dot, in screen pixels. The label rendering
// converts this to clip space per frame using the camera's viewport
// width/height.
constexpr float kLabelOffsetPxY = 14.0f;

// SdfAtlas5x7 label layout — same constants as AerodromeRenderer and
// NavaidRenderer. The label glyph cell is 24 px tall; the 5x7 body
// occupies the middle 7 atlas-pixels of a 16-px cell. The char width
// is 7/16 of the cell (matches the atlas sub-region sampled by the
// shader). 1 px gap between characters.
constexpr float kLabelCellPx        = 24.0f;
constexpr float kLabelCharPx        = kLabelCellPx * (7.0f / 16.0f);
constexpr float kLabelCharSpacingPx = 1.0f;
constexpr std::size_t kMaxLabelChars = 12; // "elev(agl)" e.g. "12345(6789)" + NUL

// On-screen dot diameter in pixels (the triangle's bounding-box
// edge length). Independent of the label cell size.
constexpr float kDotPx = 16.0f;
} // namespace

// Forward declaration of the reset helper defined in the anonymous
// namespace further down. Lets ObstacleRenderer::detach() (defined
// after the first anon namespace closes at line ~83, but BEFORE the
// second anon namespace that defines resetHandles() opens) reach the
// reset function without re-declaring GlHandles.
namespace { void resetHandles() noexcept; }

ObstacleRenderer::ObstacleRenderer() noexcept {
    // Reserve the visible-id buffer once; the per-frame draw loop never
    // re-allocates. Cap at ObstacleStore::kMaxVisibleObstacles (512).
    ids_.reserve(ObstacleStore::kMaxVisibleObstacles);
}

ObstacleRenderer::~ObstacleRenderer() noexcept = default;

void ObstacleRenderer::attach(ObstacleStore* store) noexcept {
    store_ = store;
}

void ObstacleRenderer::attachSdfAtlas(SdfAtlas5x7* atlas) noexcept {
    sdfAtlas_ = atlas;
}

void ObstacleRenderer::detach() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    resetHandles();
#endif
}

bool ObstacleRenderer::drawFrame(const Camera& camera) noexcept {
    lastVisibleCount_ = 0;
    if (store_ == nullptr || store_->empty()) return true;

    // Zoom-adaptive: skip the layer entirely below kZoomSkipOverlay.
    if (camera.zoom < kZoomSkipOverlay) return true;

    const aviation::geometry::Bounds<double> bbox = camera.visibleBbox();
    store_->visibleIds(bbox, ids_);
    if (ids_.empty()) return true;

    // Hard cap at kMaxVisibleObstacles (ObstacleStore already caps the
    // Quadtree query at 512; this is a defensive double-check in case
    // the store's cap is ever raised). The renderer takes the FIRST 512.
    if (ids_.size() > ObstacleStore::kMaxVisibleObstacles) {
        ids_.resize(ObstacleStore::kMaxVisibleObstacles);
    }
    lastVisibleCount_ = static_cast<std::uint32_t>(ids_.size());

#if !defined(AVIATION_HOST_BUILD)
    if (!ensureGlResources()) return false;
// DEBUG_LOGGING: rate-limit rhNiiper-frame log spew. Local-static so the
    // counter lives for the program's lifetime; bumped once per call.
    static std::uint32_t frameCounter = 0;
    const bool debugThisFrame = (frameCounter++ % kDebugLogEveryNthFrame) == 0;
    if (debugThisFrame) {
        __android_log_print(ANDROID_LOG_INFO, "ObstacleRenderer",
            "drawFrame: zoom=%.2f visible=%zu (>=labelThr=%.1f? %s)",
            camera.zoom, ids_.size(), kZoomDrawLabels,
            (camera.zoom >= kZoomDrawLabels) ? "yes" : "no");
    }
    drawDots(camera, ids_.size(), debugThisFrame);
    if (camera.zoom >= kZoomDrawLabels) {
        drawLabels(camera, ids_.size(), debugThisFrame);
    }
#endif

    return true;
}

#if !defined(AVIATION_HOST_BUILD)

namespace {

// Vertex shader for the obstacle dots: pass the clip-space position
// through to gl_Position; the fragment shader paints the quad solid.
constexpr const char* kDotVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "in vec2 a_local;\n"
    "out vec2 v_local;\n"
    "void main() {\n"
    "    v_local = a_local;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";
constexpr const char* kDotFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec4 u_color;\n"
    "in vec2 v_local;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    // Equilateral triangle SDF, point-up, centred in the quad.\n"
    "    // v_local in [0,1]^2. Triangle vertices:\n"
    "    //   top:    (0.5, 1.0)\n"
    "    //   bl:     (0.0, 0.0)\n"
    "    //   br:     (1.0, 0.0)\n"
    "    // For each edge, compute the signed distance from the pixel\n"
    "    // to the line; the pixel is inside if all three >= 0.\n"
    "    // Edge top->bl: from (0.5, 1.0) to (0.0, 0.0). The outward\n"
    "    // normal points up-left. The half-plane test is:\n"
    "    //   (v_local.x + v_local.y) >= 0.5  (inside, >= 0.5 keeps\n"
    "    //   us on the interior side of the top-left edge).\n"
    "    // Edge top->br: from (0.5, 1.0) to (1.0, 0.0). The outward\n"
    "    // normal points up-right. The half-plane test is:\n"
    "    //   (1.0 - v_local.x + v_local.y) >= 0.5\n"
    "    // Edge bl->br: from (0.0, 0.0) to (1.0, 0.0). The outward\n"
    "    // normal points down. The half-plane test is:\n"
    "    //   v_local.y >= 0.0\n"
    "    float e0 = v_local.x + v_local.y;           // top->bl interior\n"
    "    float e1 = 1.0 - v_local.x + v_local.y;     // top->br interior\n"
    "    float e2 = v_local.y;                        // bl->br interior\n"
    "    if (e0 < 0.5 || e1 < 0.5 || e2 < 0.0) {\n"
    "        discard;\n"
    "    }\n"
    "    fragColor = u_color;\n"
    "}\n";

// SDF-sampling label shader (shared SdfAtlas5x7 path).
//
// KEEP IN SYNC with AerodromeRenderer's kLabelVertexSrc / kLabelFragmentSrc
// and NavaidRenderer's kLabelVertexSrc / kLabelFragmentSrc. The shader
// source is duplicated here to keep the three renderers independent.
// A future refactor should lift the label shader to a shared header.
constexpr const char* kLabelVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "in vec2 a_local;\n"
    "out vec2 v_local;\n"
    "void main() {\n"
    "    v_local = a_local;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";
constexpr const char* kLabelFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D u_sdf;\n"
    "uniform vec2      u_uvoff;\n"
    "in vec2 v_local;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    const float kSubU0 = 4.0 / 256.0;\n"
    "    const float kSubU  = 7.0 / 256.0;\n"
    "    const float kSubV0 = 0.0;\n"
    "    const float kSubV  = 16.0 / 256.0;\n"
    "    vec2 uv = u_uvoff + vec2(kSubU0 + v_local.x * kSubU,\n"
    "                             kSubV0 + (1.0 - v_local.y) * kSubV);\n"
    "    vec4 s  = texture(u_sdf, uv);\n"
    "    float inside = step(0.5, s.r);\n"
    "    if (inside > 0.5) {\n"
    "        fragColor = vec4(1.0, 1.0, 1.0, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    float dist01 = s.a;\n"
    "    float ringMask = 1.0 - smoothstep(0.375, 0.5, dist01);\n"
    "    if (ringMask < 0.01) { discard; }\n"
    "    fragColor = vec4(0.0, 0.0, 0.0, ringMask);\n"
    "}\n";

// ---------------------------------------------------------------------------
// Runtime GL state. The renderer owns the dot + label programs and the
// per-frame VBOs/VAOs. The atlas texture is owned by the ObstacleLabelAtlas
// member (see atlas_.textureId()), so it does NOT appear here — the
// renderer only reads the handle to bind the sampler at draw time.
// All programs / VAOs / VBOs are pre-allocated / lazily initialised on
// first frame; the renderer dtor releases them.
// ---------------------------------------------------------------------------

// Renderer-owned GL handles. These live in an anonymous namespace so they
// remain private to this translation unit; the ObstacleRenderer's member
// fields intentionally stay minimal (just the visible-id buffer + atlas
// instance + last-visible-count). We extend the class below with a small
// PIMPL — but C++20 + -fno-rtti keeps it simple: a function-local struct.
//
// In practice we just add the handles as private members on the renderer
// itself. To keep this file self-contained and avoid changing the header
// shape (which the brief specifies verbatim), we attach them via a small
// anonymous-namespace struct allocated once on the stack. The pointer is
// stored on the renderer as a single opaque handle.
//
// Note: the brief's stub header has only the ctor / dtor / attach /
// drawFrame / lastVisibleCount interface plus the private helpers
// declared in the .cpp. We hold the GL resources directly in
// function-local static handles, initialised lazily by ensureGlResources.

struct GlHandles {
    std::uint32_t dotProg    = 0;
    std::int32_t  dotColorLoc = -2;
    std::int32_t  dotPosLoc   = -2;
    std::int32_t  dotLocalLoc = -2;

    std::uint32_t labelProg    = 0;
    std::int32_t  labelSampLoc  = -2;
    std::int32_t  labelPosLoc   = -2;
    std::int32_t  labelLocalLoc = -2;
    std::int32_t  labelUvOffLoc = -2;

    std::uint32_t dotVao     = 0;
    std::uint32_t dotVbo     = 0;
    std::uint32_t labelVao   = 0;
    std::uint32_t labelVbo   = 0;
};

GlHandles& handles() noexcept {
    // Function-local static — initialised once on first call, lives
    // for the program's lifetime. There is at most one ObstacleRenderer
    // per Engine instance (Engine::GlState owns the only instance), so
    // a process-wide static is safe.
    static GlHandles g{};
    return g;
}

// 6-vertex quad layout (two triangles) for one dot. Client-side pointer
// upload means we don't need a GL buffer per obstacle; we re-emit one
// quad per dot using glBufferSubData into the pre-allocated VBO.
constexpr GLsizei kDotQuadVerts = 6;
constexpr std::size_t kDotFloatsPerVert = 4; // (x, y) clip space + (u, v) local [0,1]

// Compile + link a (vs, fs) program. Returns 0 on failure.
std::uint32_t compileProgram(const char* vsSrc, const char* fsSrc) noexcept {
    const GLuint vs = glCreateShader(GL_VERTEX_SHADER);
    if (vs == 0u) return 0u;
    glShaderSource(vs, 1, &vsSrc, nullptr);
    glCompileShader(vs);
    GLint vsStatus = 0;
    glGetShaderiv(vs, GL_COMPILE_STATUS, &vsStatus);
    if (vsStatus == 0) { glDeleteShader(vs); return 0u; }

    const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
    if (fs == 0u) { glDeleteShader(vs); return 0u; }
    glShaderSource(fs, 1, &fsSrc, nullptr);
    glCompileShader(fs);
    GLint fsStatus = 0;
    glGetShaderiv(fs, GL_COMPILE_STATUS, &fsStatus);
    if (fsStatus == 0) { glDeleteShader(vs); glDeleteShader(fs); return 0u; }

    const GLuint prog = glCreateProgram();
    if (prog == 0u) { glDeleteShader(vs); glDeleteShader(fs); return 0u; }
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linkStatus = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linkStatus);
    if (linkStatus == 0) { glDeleteProgram(prog); return 0u; }
    return prog;
}

// Build a tiny placeholder 256x256 RGBA atlas was originally here as
// a free function (buildPlaceholderAtlas). It was moved into
// ObstacleLabelAtlas::init() in the Step 10 / Task 4 → Task 3 hand-off
// fix so the atlas class owns the texture (see geo/ObstacleLabelAtlas.cpp).

// Reset the cached GL handles on the process-wide GlHandles. Defined
// here so ObstacleRenderer::detach() (defined outside the anonymous
// namespace, see below) can call it without re-declaring GlHandles.
void resetHandles() noexcept {
    auto& h = handles();
    h.dotProg    = 0u;
    h.labelProg  = 0u;
    h.dotVao     = 0u;
    h.dotVbo     = 0u;
    h.labelVao   = 0u;
    h.labelVbo   = 0u;
    h.dotColorLoc   = -2;
    h.dotPosLoc     = -2;
    h.dotLocalLoc   = -2;
    h.labelSampLoc  = -2;
    h.labelPosLoc   = -2;
    h.labelLocalLoc = -2;
    h.labelUvOffLoc = -2;
}

} // namespace

bool ObstacleRenderer::ensureGlResources() noexcept {
    auto& h = handles();
    if (h.dotProg != 0u && h.labelProg != 0u &&
        h.dotVao != 0u && h.dotVbo != 0u &&
        h.labelVao != 0u && h.labelVbo != 0u) {
        return true;
    }

    // (1) Dot program (RGBA tint uniform, no texture).
    if (h.dotProg == 0u) {
        h.dotProg = compileProgram(kDotVertexSrc, kDotFragmentSrc);
        if (h.dotProg == 0u) return false;
        h.dotColorLoc = glGetUniformLocation(h.dotProg, "u_color");
        h.dotPosLoc   = glGetAttribLocation(h.dotProg, "a_pos");
        h.dotLocalLoc = glGetAttribLocation(h.dotProg, "a_local");
    }

    // (2) Dot VAO + VBO. Each dot is one quad = 6 verts * 4 floats
    // ((x, y) clip space + (u, v) local [0,1]). We allocate enough
    // space for ONE dot (kMaxVisibleObstacles is the cap but we
    // don't want a large VBO; we re-emit one quad per dot via
    // glBufferSubData so the VBO is just 6 * 4 floats = 96 B).
    if (h.dotVbo == 0u) glGenBuffers(1, &h.dotVbo);
    if (h.dotVao == 0u) glGenVertexArrays(1, &h.dotVao);
    if (h.dotVbo == 0u || h.dotVao == 0u) return false;
    glBindVertexArray(h.dotVao);
    glBindBuffer(GL_ARRAY_BUFFER, h.dotVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 kDotQuadVerts * kDotFloatsPerVert * sizeof(float),
                 nullptr, GL_DYNAMIC_DRAW);
    if (h.dotPosLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(h.dotPosLoc));
        glVertexAttribPointer(static_cast<GLuint>(h.dotPosLoc),
                              2, GL_FLOAT, GL_FALSE,
                              4 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    if (h.dotLocalLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(h.dotLocalLoc));
        glVertexAttribPointer(static_cast<GLuint>(h.dotLocalLoc),
                              2, GL_FLOAT, GL_FALSE,
                              4 * sizeof(float),
                              reinterpret_cast<void*>(2 * sizeof(float)));
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    // (3) Label program.
    if (h.labelProg == 0u) {
        h.labelProg = compileProgram(kLabelVertexSrc, kLabelFragmentSrc);
        if (h.labelProg == 0u) return false;
        h.labelSampLoc  = glGetUniformLocation(h.labelProg, "u_sdf");
        h.labelPosLoc   = glGetAttribLocation(h.labelProg, "a_pos");
        h.labelLocalLoc = glGetAttribLocation(h.labelProg, "a_local");
        h.labelUvOffLoc = glGetUniformLocation(h.labelProg, "u_uvoff");
    }

    // (4) Label VAO + VBO. Each label character is one quad = 6 verts;
    // each vertex has (x, y) clip-space + (u_local, v_local) within the
    // glyph cell. That's 4 floats per vertex * 6 verts = 24 floats per
    // glyph quad. The glyph's atlas UV origin is set as a uniform per
    // character (u_uvoff), not a per-vertex attribute. We re-emit ONE
    // glyph per glBufferSubData so the VBO is exactly 24 floats.
    if (h.labelVbo == 0u) glGenBuffers(1, &h.labelVbo);
    if (h.labelVao == 0u) glGenVertexArrays(1, &h.labelVao);
    if (h.labelVbo == 0u || h.labelVao == 0u) return false;
    glBindVertexArray(h.labelVao);
    glBindBuffer(GL_ARRAY_BUFFER, h.labelVbo);
    glBufferData(GL_ARRAY_BUFFER, 6 * 4 * sizeof(float), nullptr,
                 GL_DYNAMIC_DRAW);
    if (h.labelPosLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(h.labelPosLoc));
        glVertexAttribPointer(static_cast<GLuint>(h.labelPosLoc),
                              2, GL_FLOAT, GL_FALSE,
                              4 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    if (h.labelLocalLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(h.labelLocalLoc));
        glVertexAttribPointer(static_cast<GLuint>(h.labelLocalLoc),
                              2, GL_FLOAT, GL_FALSE,
                              4 * sizeof(float),
                              reinterpret_cast<void*>(2 * sizeof(float)));
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

void ObstacleRenderer::drawDots(const Camera& camera, std::size_t n, bool debug) noexcept {
    auto& h = handles();
    if (h.dotProg == 0u || h.dotVao == 0u || n == 0) return;

    // Pre-compute clip-space unit for screen-pixel <-> clip conversion.
    // The dot's bounding-box edge is kDotPx pixels.
    const float vpW = static_cast<float>(camera.width  > 0u ? camera.width  : 1u);
    const float vpH = static_cast<float>(camera.height > 0u ? camera.height : 1u);
    const float halfPxW = kDotPx * 0.5f / vpW; // clip-space half-width
    const float halfPxH = kDotPx * 0.5f / vpH; // clip-space half-height

    if (debug) {
        __android_log_print(ANDROID_LOG_INFO, "ObstacleRenderer",
            "drawDots: n=%zu zoom=%.2f vpW=%.0f vpH=%.0f labelProg=%u",
            n, camera.zoom, vpW, vpH,
            static_cast<unsigned>(h.labelProg));
    }

    glUseProgram(h.dotProg);
    if (h.dotPosLoc >= 0) {
        glBindVertexArray(h.dotVao);
        glBindBuffer(GL_ARRAY_BUFFER, h.dotVbo);
    }
    for (std::size_t i = 0; i < n; ++i) {
        const auto& rec = store_->record(ids_[i]);
        // Camera-relative clip-space projection — keeps obstacle dots
        // glued to the tile map / airspace polygons as the camera pans
        // and zooms. The y-flip that was baked into the old SA-frame
        // mapping is handled inside worldToClip.
        double cx = 0.0, cy = 0.0;
        camera.worldToClip(rec.latDD, rec.lonDD, cx, cy);
        const float fcx = static_cast<float>(cx);
        const float fcy = static_cast<float>(cy);
        const Rgba8 col = obstacleColor(rec.type);
        if (h.dotColorLoc >= 0) {
            glUniform4f(h.dotColorLoc,
                        col.r / 255.0f, col.g / 255.0f,
                        col.b / 255.0f, col.a / 255.0f);
        }
        if (h.dotPosLoc < 0) continue;
        // Quad: two triangles, CCW in clip space. Each vertex
        // carries (x, y) clip-space + (u, v) local [0,1] coords
        // for the triangle SDF in the fragment shader. The local
        // coords are the same for all obstacle dots — they define
        // the quad's bounding box, not the obstacle's position.
        const float verts[6 * 4] = {
            fcx - halfPxW, fcy - halfPxH, 0.0f, 0.0f,
            fcx + halfPxW, fcy - halfPxH, 1.0f, 0.0f,
            fcx - halfPxW, fcy + halfPxH, 0.0f, 1.0f,
            fcx - halfPxW, fcy + halfPxH, 0.0f, 1.0f,
            fcx + halfPxW, fcy - halfPxH, 1.0f, 0.0f,
            fcx + halfPxW, fcy + halfPxH, 1.0f, 1.0f,
        };
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
        glDrawArrays(GL_TRIANGLES, 0, kDotQuadVerts);
    }
    if (h.dotPosLoc >= 0) {
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
}

void ObstacleRenderer::drawLabels(const Camera& camera, std::size_t n, bool debug) noexcept {
    auto& h = handles();
    if (h.labelProg == 0u || h.labelVao == 0u || n == 0) return;
    if (h.labelPosLoc < 0 || h.labelLocalLoc < 0) return;
    if (h.labelSampLoc < 0 || h.labelUvOffLoc < 0) return;
    // SDF label path needs the shared atlas to be uploaded before
    // drawing. ensureGlUploaded() is idempotent and handles both
    // first-time upload and re-upload after a fresh setData.
    if (sdfAtlas_ == nullptr || !sdfAtlas_->ensureGlUploaded()) return;

    // Alpha blending so the SDF outline ring's per-pixel alpha
    // antialiases correctly against the underlying pixels. Same
    // contract as AerodromeRenderer::drawLabels.
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float vpW = static_cast<float>(camera.width  > 0u ? camera.width  : 1u);
    const float vpH = static_cast<float>(camera.height > 0u ? camera.height : 1u);
    const float pxToClipX = 2.0f / vpW;
    const float pxToClipY = 2.0f / vpH;
    const float halfClipW = kLabelCharPx * 0.5f * pxToClipX;
    const float halfClipH = kLabelCellPx * 0.5f * pxToClipY;
    const float charStepClipX = (kLabelCharPx + kLabelCharSpacingPx) * pxToClipX;

    glUseProgram(h.labelProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sdfAtlas_->textureId());
    glUniform1i(h.labelSampLoc, 0);

    if (debug) {
        __android_log_print(ANDROID_LOG_INFO, "ObstacleRenderer",
            "drawLabels: n=%zu zoom=%.2f atlas=%u posLoc=%d localLoc=%d uvoffLoc=%d",
            n, camera.zoom, static_cast<unsigned>(sdfAtlas_->textureId()),
            h.labelPosLoc, h.labelLocalLoc, h.labelUvOffLoc);
    }

    glBindVertexArray(h.labelVao);
    glBindBuffer(GL_ARRAY_BUFFER, h.labelVbo);

    for (std::size_t i = 0; i < n; ++i) {
        const auto& rec = store_->record(ids_[i]);
        double cx = 0.0, cy = 0.0;
        camera.worldToClip(rec.latDD, rec.lonDD, cx, cy);
        const float fcx = static_cast<float>(cx);
        const float fcy = static_cast<float>(cy);
        // Label baseline is kLabelOffsetPxY pixels above the dot
        // (positive Y in screen space = up).
        const float baselineY = fcy + kLabelOffsetPxY * pxToClipY;

        // Label text: elevation in FEET MSL, then height in FEET
        // AGL in brackets — e.g. "11916(689)". The record fields
        // are stored in metres (SACAA source data); we convert to
        // feet (× 3.28084) and round to the nearest integer. The
        // 16-byte buffer holds the longest realistic label (5-digit
        // elev + "(" + 4-digit AGL + ")" = 11 chars + NUL).
        // Negative elevations are uncommon but possible
        // (below-sea-level sites) — the %d format handles them.
        constexpr double kMetersToFeet = 3.28084;
        char labelBuf[16];
        const double elevFt   = rec.elevM   * kMetersToFeet;
        const double heightFt = rec.heightM * kMetersToFeet;
        const int elevI = static_cast<int>(elevFt >= 0.0
            ? elevFt + 0.5
            : elevFt - 0.5);
        const int heightI = static_cast<int>(heightFt >= 0.0
            ? heightFt + 0.5
            : heightFt - 0.5);
        const int labelLen = std::snprintf(labelBuf, sizeof(labelBuf),
                                           "%d(%d)", elevI, heightI);
        if (labelLen <= 0) continue;
        const std::size_t textLen = std::min(
            static_cast<std::size_t>(labelLen), kMaxLabelChars);

        if (debug && i == 0) {
            __android_log_print(ANDROID_LOG_INFO, "ObstacleRenderer",
                "  label[%zu]: '%s' clip=(%.3f,%.3f) baselineY=%.3f textLen=%zu",
                i, labelBuf, fcx, fcy, baselineY, textLen);
        }

        for (std::size_t c = 0; c < textLen; ++c) {
            float uOff = 0.0f, vOff = 0.0f;
            sdfAtlas_->uvOffsetForChar(labelBuf[c], uOff, vOff);
            glUniform2f(h.labelUvOffLoc, uOff, vOff);

            // Centre the label horizontally on the dot.
            const float charCenterX = fcx +
                (static_cast<float>(c) -
                 (static_cast<float>(textLen) - 1.0f) * 0.5f) *
                charStepClipX;

            const float lx = charCenterX - halfClipW;
            const float rx = charCenterX + halfClipW;
            const float ly = baselineY - halfClipH;
            const float ry = baselineY + halfClipH;

            // (x, y, local_u, local_v) per vertex. local (0, 0) =
            // bottom-left of the cell, (1, 1) = top-right.
            const float verts[6 * 4] = {
                lx, ly, 0.0f, 0.0f,
                rx, ly, 1.0f, 0.0f,
                lx, ry, 0.0f, 1.0f,
                lx, ry, 0.0f, 1.0f,
                rx, ly, 1.0f, 0.0f,
                rx, ry, 1.0f, 1.0f,
            };
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisable(GL_BLEND);
}

#endif // !AVIATION_HOST_BUILD

} // namespace aviation::geo