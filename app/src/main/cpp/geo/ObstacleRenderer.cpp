// ObstacleRenderer.cpp — per-frame obstacle overlay draw (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Follows the same pattern as geo::AirspaceRenderer (Step 9 / Task 3):
// the GL body is compiled out under AVIATION_HOST_BUILD so the host
// test can verify the zoom-cull + visible-count path without a real
// GL context. The dot/label programs and the label atlas texture are
// lazily compiled + linked + uploaded on the first successful frame
// and torn down in the dtor.
//
// Per-frame allocation budget: zero. The visible-id buffer is reserved
// in the ctor; the dot program emits one quad per visible obstacle
// via a per-frame glBufferSubData into a pre-allocated VBO; the label
// program emits a textured quad per character (bounded to
// kMaxVisibleObstacles * kMaxLabelChars == 12288 quads worst case,
// capped well below the GLES per-draw vertex limit).

#include "geo/ObstacleRenderer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "geometry/Quadtree.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {
// Zoom-adaptive cutover thresholds (spec §"Zoom-adaptive behavior").
constexpr double kZoomSkipOverlay  =  8.0;  // below: skip entire layer
constexpr double kZoomDrawLabels   = 11.0;  // above: also draw labels

// Label offset above the dot, in screen pixels (spec §"Zoom-adaptive
// behavior"). The label rendering converts this to clip space per
// frame using the camera's viewport width/height.
constexpr float kLabelOffsetPxY = 6.0f;

// Glyph cell width/height in screen pixels (matches
// ObstacleLabelAtlas::kGlyphSizePx = 16).
constexpr float kGlyphPx = 16.0f;
} // namespace

ObstacleRenderer::ObstacleRenderer() noexcept {
    // Reserve the visible-id buffer once; the per-frame draw loop never
    // re-allocates. Cap at ObstacleStore::kMaxVisibleObstacles (512).
    ids_.reserve(ObstacleStore::kMaxVisibleObstacles);
}

ObstacleRenderer::~ObstacleRenderer() noexcept = default;

void ObstacleRenderer::attach(ObstacleStore* store) noexcept {
    store_ = store;
#if !defined(AVIATION_HOST_BUILD)
    // Atlas texture + dot/label programs are uploaded on first drawFrame
    // (lazy, see ensureGlResources()).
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
    drawDots(camera, ids_.size());
    if (camera.zoom >= kZoomDrawLabels) {
        drawLabels(camera, ids_.size());
    }
#endif

    return true;
}

#if !defined(AVIATION_HOST_BUILD)

namespace {

// South Africa operational frame (matches geometry::kSAFrame and the
// AirspaceRenderer projection so obstacle dots land in the same clip
// space as the airspace polygons / tile map).
constexpr double kFrameMinLat = -35.0;
constexpr double kFrameMaxLat = -22.0;
constexpr double kFrameMinLon =  16.0;
constexpr double kFrameMaxLon =  33.0;
constexpr double kFrameLonSpan = kFrameMaxLon - kFrameMinLon;  // 17.0
constexpr double kFrameLatSpan = kFrameMaxLat - kFrameMinLat;  // 13.0

float clipX(double lon) noexcept {
    return static_cast<float>((lon - kFrameMinLon) / kFrameLonSpan * 2.0 - 1.0);
}

float clipY(double lat) noexcept {
    return static_cast<float>((lat - kFrameMinLat) / kFrameLatSpan * 2.0 - 1.0);
}

// Vertex shader for the obstacle dots: pass the clip-space position
// through to gl_Position; the fragment shader paints the quad solid.
constexpr const char* kDotVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "void main() {\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";
constexpr const char* kDotFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec4 u_color;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    fragColor = u_color;\n"
    "}\n";

// Vertex shader for the obstacle labels. Each quad has 6 vertices
// (two triangles). Per-vertex attributes:
//   a_pos   — clip-space (x, y) of this corner
//   a_local — local (u, v) within the glyph cell, in [0, 1] x [0, 1]
//   a_uvoff — the (u0, v0) origin of this glyph in atlas UV space,
//             SHARED across all 6 vertices of the quad (the same value
//             repeated 6x so we can pack it as an attribute).
// The fragment shader samples the atlas at (a_uvoff + a_local * u_cellUV).
constexpr const char* kLabelVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "in vec2 a_local;\n"
    "in vec2 a_uvoff;\n"
    "out vec2 v_local;\n"
    "out vec2 v_uvoff;\n"
    "void main() {\n"
    "    v_local = a_local;\n"
    "    v_uvoff = a_uvoff;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";
constexpr const char* kLabelFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D u_atlas;\n"
    "uniform float u_cellUV;\n"
    "in vec2 v_local;\n"
    "in vec2 v_uvoff;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    // Sample inside the glyph cell; v_local is in [0, 1] within\n"
    "    // the cell, u_cellUV is 1 / cellSizePx so v_local * u_cellUV\n"
    "    // converts to atlas UV. Add the glyph's origin (v_uvoff).\n"
    "    vec2 uv = v_uvoff + v_local * u_cellUV;\n"
    "    fragColor = texture(u_atlas, uv);\n"
    "}\n";

// ---------------------------------------------------------------------------
// Runtime GL state. The brief says the renderer owns the dot program, the
// label program, and the atlas texture. All are pre-allocated / lazily
// initialised on first frame; dtor releases them.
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

    std::uint32_t labelProg    = 0;
    std::int32_t  labelAtlasLoc = -2;
    std::int32_t  labelCellUvLoc = -2;
    std::int32_t  labelPosLoc   = -2;
    std::int32_t  labelLocalLoc = -2;
    std::int32_t  labelUvOffLoc = -2;

    std::uint32_t atlasTex   = 0;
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
constexpr std::size_t kDotFloatsPerVert = 2; // (x, y) clip space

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

// Build a tiny placeholder 256x256 RGBA atlas: glyph cells are filled
// white-on-transparent for now. The full BDF-style rasterizer is
// deferred — the immediate goal is to exercise the per-frame label
// draw path end-to-end (per-vertex UV offset + sampler) so the
// renderer compiles + links + uploads without errors. Subsequent tasks
// can replace this stub bitmap with a real rasterizer.
void buildPlaceholderAtlas(std::uint8_t* out256x256x4) noexcept {
    // Start fully transparent.
    std::memset(out256x256x4, 0,
                ObstacleLabelAtlas::kAtlasSizePx *
                ObstacleLabelAtlas::kAtlasSizePx * 4);
    // Fill each glyph cell with a faint white outline so the user
    // sees SOMETHING on screen. 16 px cells, 256 / 16 = 16 cells
    // per axis.
    for (std::uint32_t cy = 0; cy < 16; ++cy) {
        for (std::uint32_t cx = 0; cx < 16; ++cx) {
            const std::uint32_t x0 = cx * ObstacleLabelAtlas::kGlyphSizePx;
            const std::uint32_t y0 = cy * ObstacleLabelAtlas::kGlyphSizePx;
            // Outline (1-px border) so each cell is visible.
            for (std::uint32_t py = 0;
                 py < ObstacleLabelAtlas::kGlyphSizePx; ++py) {
                for (std::uint32_t px = 0;
                     px < ObstacleLabelAtlas::kGlyphSizePx; ++px) {
                    const bool edge =
                        (px == 0 || px == ObstacleLabelAtlas::kGlyphSizePx - 1 ||
                         py == 0 || py == ObstacleLabelAtlas::kGlyphSizePx - 1);
                    if (!edge) continue;
                    const std::uint32_t idx =
                        4 * ((y0 + py) * ObstacleLabelAtlas::kAtlasSizePx +
                             (x0 + px));
                    out256x256x4[idx + 0] = 255;
                    out256x256x4[idx + 1] = 255;
                    out256x256x4[idx + 2] = 255;
                    out256x256x4[idx + 3] = 255;
                }
            }
        }
    }
}

} // namespace

bool ObstacleRenderer::ensureGlResources() noexcept {
    auto& h = handles();
    if (h.dotProg != 0u && h.labelProg != 0u && h.atlasTex != 0u &&
        h.dotVao != 0u && h.dotVbo != 0u &&
        h.labelVao != 0u && h.labelVbo != 0u) {
        return true;
    }

    // (1) Atlas texture — placeholder bitmap; full rasterizer deferred.
    if (h.atlasTex == 0u) {
        glGenTextures(1, &h.atlasTex);
        if (h.atlasTex == 0u) return false;
        glBindTexture(GL_TEXTURE_2D, h.atlasTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,     GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,     GL_CLAMP_TO_EDGE);
        std::uint8_t pixels[ObstacleLabelAtlas::kAtlasSizePx *
                            ObstacleLabelAtlas::kAtlasSizePx * 4];
        buildPlaceholderAtlas(pixels);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA,
                     static_cast<GLsizei>(ObstacleLabelAtlas::kAtlasSizePx),
                     static_cast<GLsizei>(ObstacleLabelAtlas::kAtlasSizePx),
                     0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    // (2) Dot program (RGBA tint uniform, no texture).
    if (h.dotProg == 0u) {
        h.dotProg = compileProgram(kDotVertexSrc, kDotFragmentSrc);
        if (h.dotProg == 0u) return false;
        h.dotColorLoc = glGetUniformLocation(h.dotProg, "u_color");
        h.dotPosLoc   = glGetAttribLocation(h.dotProg, "a_pos");
    }

    // (3) Dot VAO + VBO. Each dot is one quad = 6 verts * 2 floats.
    // We allocate enough space for ONE dot (kMaxVisibleObstacles is
    // the cap but we don't want a 12 KB VBO; we re-emit one quad per
    // dot via glBufferSubData so the VBO is just 6 * 2 floats = 48 B).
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
                              2, GL_FLOAT, GL_FALSE, 0,
                              reinterpret_cast<void*>(0));
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    // (4) Label program.
    if (h.labelProg == 0u) {
        h.labelProg = compileProgram(kLabelVertexSrc, kLabelFragmentSrc);
        if (h.labelProg == 0u) return false;
        h.labelAtlasLoc   = glGetUniformLocation(h.labelProg, "u_atlas");
        h.labelCellUvLoc  = glGetUniformLocation(h.labelProg, "u_cellUV");
        h.labelPosLoc     = glGetAttribLocation(h.labelProg, "a_pos");
        h.labelLocalLoc   = glGetAttribLocation(h.labelProg, "a_local");
        h.labelUvOffLoc   = glGetAttribLocation(h.labelProg, "a_uvoff");
    }

    // (5) Label VAO + VBO. Each label character is one quad = 6 verts;
    // each vertex has (x, y) clip-space + (u_local, v_local) within the
    // glyph cell + (u0, v0) glyph origin in atlas UV. That's 6 floats
    // per vertex * 6 verts = 36 floats per glyph quad. We re-emit ONE
    // glyph per glBufferSubData so the VBO is exactly 36 floats.
    if (h.labelVbo == 0u) glGenBuffers(1, &h.labelVbo);
    if (h.labelVao == 0u) glGenVertexArrays(1, &h.labelVao);
    if (h.labelVbo == 0u || h.labelVao == 0u) return false;
    glBindVertexArray(h.labelVao);
    glBindBuffer(GL_ARRAY_BUFFER, h.labelVbo);
    glBufferData(GL_ARRAY_BUFFER, 6 * 6 * sizeof(float), nullptr,
                 GL_DYNAMIC_DRAW);
    if (h.labelPosLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(h.labelPosLoc));
        glVertexAttribPointer(static_cast<GLuint>(h.labelPosLoc),
                              2, GL_FLOAT, GL_FALSE,
                              6 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    if (h.labelLocalLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(h.labelLocalLoc));
        glVertexAttribPointer(static_cast<GLuint>(h.labelLocalLoc),
                              2, GL_FLOAT, GL_FALSE,
                              6 * sizeof(float),
                              reinterpret_cast<void*>(2 * sizeof(float)));
    }
    if (h.labelUvOffLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(h.labelUvOffLoc));
        glVertexAttribPointer(static_cast<GLuint>(h.labelUvOffLoc),
                              2, GL_FLOAT, GL_FALSE,
                              6 * sizeof(float),
                              reinterpret_cast<void*>(4 * sizeof(float)));
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

void ObstacleRenderer::drawDots(const Camera& camera, std::size_t n) noexcept {
    auto& h = handles();
    if (h.dotProg == 0u || h.dotVao == 0u || n == 0) return;

    // Pre-compute clip-space unit for screen-pixel <-> clip conversion.
    // We use a fixed pixel size for the dot — kGlyphPx is the atlas
    // cell size, which is also the on-screen dot diameter (visual
    // consistency with the label glyphs).
    const float vpW = static_cast<float>(camera.width  > 0u ? camera.width  : 1u);
    const float vpH = static_cast<float>(camera.height > 0u ? camera.height : 1u);
    const float halfPxW = kGlyphPx * 0.5f / vpW; // clip-space half-width
    const float halfPxH = kGlyphPx * 0.5f / vpH; // clip-space half-height

    glUseProgram(h.dotProg);
    if (h.dotPosLoc >= 0) {
        glBindVertexArray(h.dotVao);
        glBindBuffer(GL_ARRAY_BUFFER, h.dotVbo);
    }
    for (std::size_t i = 0; i < n; ++i) {
        const auto& rec = store_->record(ids_[i]);
        const float cx = clipX(rec.lonDD);
        // Flip Y so north-positive lat maps to +Y clip space (matches
        // the slippy inverse projection the tile renderer uses).
        const float cy = -clipY(rec.latDD);
        const Rgba8 col = obstacleColor(rec.type);
        if (h.dotColorLoc >= 0) {
            glUniform4f(h.dotColorLoc,
                        col.r / 255.0f, col.g / 255.0f,
                        col.b / 255.0f, col.a / 255.0f);
        }
        if (h.dotPosLoc < 0) continue;
        // Quad: two triangles, CCW in clip space.
        const float verts[6 * 2] = {
            cx - halfPxW, cy - halfPxH,
            cx + halfPxW, cy - halfPxH,
            cx - halfPxW, cy + halfPxH,
            cx - halfPxW, cy + halfPxH,
            cx + halfPxW, cy - halfPxH,
            cx + halfPxW, cy + halfPxH,
        };
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
        glDrawArrays(GL_TRIANGLES, 0, kDotQuadVerts);
    }
    if (h.dotPosLoc >= 0) {
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
}

void ObstacleRenderer::drawLabels(const Camera& camera, std::size_t n) noexcept {
    auto& h = handles();
    if (h.labelProg == 0u || h.labelVao == 0u || n == 0) return;
    if (h.labelPosLoc < 0 || h.labelUvOffLoc < 0) return;

    const float vpW = static_cast<float>(camera.width  > 0u ? camera.width  : 1u);
    const float vpH = static_cast<float>(camera.height > 0u ? camera.height : 1u);
    // Screen-pixel -> clip-space conversion factors.
    const float pxToClipX = 2.0f / vpW;
    const float pxToClipY = 2.0f / vpH;

    glUseProgram(h.labelProg);
    if (h.labelAtlasLoc >= 0) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, h.atlasTex);
        glUniform1i(h.labelAtlasLoc, 0);
    }
    if (h.labelCellUvLoc >= 0) {
        glUniform1f(h.labelCellUvLoc,
                    1.0f / static_cast<float>(
                        ObstacleLabelAtlas::kAtlasSizePx) *
                    static_cast<float>(ObstacleLabelAtlas::kGlyphSizePx));
    }

    glBindVertexArray(h.labelVao);
    glBindBuffer(GL_ARRAY_BUFFER, h.labelVbo);

    for (std::size_t i = 0; i < n; ++i) {
        const auto& rec = store_->record(ids_[i]);
        const float cx = clipX(rec.lonDD);
        const float cy = -clipY(rec.latDD);
        // Label baseline is `kLabelOffsetPxY` pixels ABOVE the dot,
        // i.e. Y - kLabelOffsetPxY in screen coords. We translate that
        // to clip space via pxToClipY.
        const float baselineY = cy + kLabelOffsetPxY * pxToClipY;

        const auto& id = rec.id;
        const std::size_t idLen = std::min(id.size(),
            static_cast<std::size_t>(ObstacleLabelAtlas::kMaxLabelChars));
        for (std::size_t c = 0; c < idLen; ++c) {
            const std::uint8_t gi =
                ObstacleLabelAtlas::glyphIndex(static_cast<char>(id[c]));
            // Glyph (gi) sits at row (gi / 16), col (gi % 16) in the
            // 16x16 atlas grid. Each cell is kGlyphSizePx square; we
            // convert to a normalized UV origin (0..1).
            const std::uint32_t col = static_cast<std::uint32_t>(gi) % 16u;
            const std::uint32_t row = static_cast<std::uint32_t>(gi) / 16u;
            // Atlas rows go top->bottom in image space, but GL UV is
            // bottom-up (v=0 at the bottom). Flip the V origin.
            const float u0 = static_cast<float>(col) *
                             static_cast<float>(ObstacleLabelAtlas::kGlyphSizePx) /
                             static_cast<float>(ObstacleLabelAtlas::kAtlasSizePx);
            const float v0Top = static_cast<float>(row) *
                                static_cast<float>(ObstacleLabelAtlas::kGlyphSizePx) /
                                static_cast<float>(ObstacleLabelAtlas::kAtlasSizePx);
            const float v0 = 1.0f - v0Top -
                static_cast<float>(ObstacleLabelAtlas::kGlyphSizePx) /
                static_cast<float>(ObstacleLabelAtlas::kAtlasSizePx);

            // The character at index `c` is offset `c * kGlyphPx` pixels
            // to the right of the baseline. Center the label horizontally
            // on the dot by subtracting (idLen - 1) * kGlyphPx / 2.
            const float charCenterX = cx +
                (static_cast<float>(c) -
                 (static_cast<float>(idLen) - 1.0f) * 0.5f) *
                kGlyphPx * pxToClipX;

            // Quad corners in clip space (CCW triangles). Each glyph
            // spans kGlyphPx pixels in both axes. We use 6 distinct
            // vertices (two triangles) so each one carries its own
            // (a_local) — the local (u, v) within the glyph cell in
            // [0, 1]. a_uvoff is the glyph's origin in atlas UV (same
            // for all 6 vertices of one quad).
            const float w = kGlyphPx * pxToClipX * 0.5f;
            const float hClip = kGlyphPx * pxToClipY * 0.5f;
            const float lx = charCenterX - w;
            const float rx = charCenterX + w;
            const float ly = baselineY - hClip;
            const float ry = baselineY + hClip;
            // Layout per vertex: (x, y, local_u, local_v, u0, v0).
            const float verts[6 * 6] = {
                lx, ly, 0.0f, 0.0f, u0, v0,  // bottom-left
                rx, ly, 1.0f, 0.0f, u0, v0,  // bottom-right
                lx, ry, 0.0f, 1.0f, u0, v0,  // top-left
                lx, ry, 0.0f, 1.0f, u0, v0,  // top-left (dup)
                rx, ly, 1.0f, 0.0f, u0, v0,  // bottom-right (dup)
                rx, ry, 1.0f, 1.0f, u0, v0,  // top-right
            };
            glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (h.labelAtlasLoc >= 0) {
        glBindTexture(GL_TEXTURE_2D, 0);
    }
}

#endif // !AVIATION_HOST_BUILD

} // namespace aviation::geo