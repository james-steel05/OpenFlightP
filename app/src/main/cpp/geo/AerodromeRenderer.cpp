// AerodromeRenderer.cpp — per-frame aerodrome/helistop overlay draw
//                         (Phase 2 VFR chart styling + Phase 2
//                          follow-up SDF label path)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// One frame, three steps:
//   (1) Zoom-cull the overlay layer (skip below kZoomSkipOverlay).
//   (2) Query the Quadtree for visible facility ids.
//   (3) For each visible facility:
//         a) draw a procedural "tick-circle" symbol — blue circle
//            with a black ring, four axis-aligned ticks (also blue
//            with a black ring) protruding from the cardinal edges,
//            and a white diagonal strikethrough. All on one quad
//            rendered by the fragment shader. No per-vertex geometry
//            branching; the shader is pure step / smoothstep / mix.
//         b) draw the ICAO label (or Name if ICAO is empty) above
//            the symbol. The label path samples a pre-baked 256x256
//            RGBA8 SDF font atlas (256 KB VRAM, 64 KB asset) so the
//            glyph edge is antialiased in the fragment shader via
//            smoothstep on the chamfer distance. The atlas is loaded
//            by the engine's GlState and bound here as a sampler.
//            Each character is one quad (kLabelCellPx on screen);
//            the per-character cell UV offset is a 2-float uniform
//            so one glUniform2f per char + one glBufferSubData +
//            one glDrawArrays.

#include "geo/AerodromeRenderer.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#endif
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "geometry/Quadtree.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {

// Markers should be visible at any reasonable zoom (FAC, SACAA, etc.
// are useful even at low zoom for orientation). Skip below this so
// the overlay doesn't pollute the world view.
constexpr double kZoomSkipOverlay = 7.0;

// DEBUG_LOGGING: per-frame log throttle. Once per second is enough.
constexpr std::uint32_t kDebugLogEveryNthFrame = 60;

// Constant on-screen pixel size of the symbol. 40 px = the full
// symbol span (24 px circle + 2 x 8 px ticks). The label baseline
// is offset above the top of the symbol by kLabelOffsetPxY.
constexpr float kSymbolPx = 40.0f;

// Label baseline offset above the symbol centre, in screen pixels.
// The symbol spans ±20 px (kSymbolPx/2). The label glyph cell is
// 16 px tall, scaled to kLabelCellPx on screen; the actual text is
// at cell rows 4..10. With kLabelOffsetPxY = 30 the entire label
// sits well above the symbol.
constexpr float kLabelOffsetPxY = 30.0f;

// On-screen cell size. The procedural shader does its own antialias
// by reading the cell-pixel grid at 1:1, so the screen size of each
// cell-pixel is the only knob. 24 px gives a 7-tall text rendered
// at ~10 screen px — readable on a phone at typical zoom levels.
// This constant is the cell's VERTICAL extent on screen. The
// horizontal width per character is kLabelCharPx (= 5/16 of the
// cell) — see below.
constexpr float kLabelCellPx = 24.0f;

// Per-character quad width on screen. The shader samples a
// 7-atlas-pixel-wide sub-region of the cell (5-px body + 1-px
// outline on each side) — sampling only the body would put the
// outline pixels outside the screen quad. With 1.5 screen pixels
// per atlas pixel (16 atlas pixels = 24 screen pixels), the 7-px
// sub-region is 7 * 1.5 = 10.5 screen pixels. The 5-px body
// inside the sub-region is 5 * 1.5 = 7.5 screen pixels (the same
// body width as before); the 1-px outline is 1.5 screen pixels
// on each side, fully contained within the 10.5-px quad.
constexpr float kLabelCharPx      = kLabelCellPx * (7.0f / 16.0f);
constexpr float kLabelCharSpacingPx = 1.0f;  // 1 px gap between chars

} // namespace

AerodromeRenderer::AerodromeRenderer() noexcept {
    // Reserve the per-frame id buffer once; the per-frame draw loop
    // never re-allocates.
    adIds_.reserve(AerodromeStore::kMaxVisibleAerodromes);
}

AerodromeRenderer::~AerodromeRenderer() noexcept = default;

void AerodromeRenderer::attach(AerodromeStore* store) noexcept {
    // No GL work here. attach() is invoked from the JNI worker
    // thread (see Engine::openAerodromesDatabaseFromText) and the
    // EGL context is NOT current there. All GL resources are built
    // lazily on the GL thread from ensureGlResources().
    store_ = store;
}

void AerodromeRenderer::attachSdfAtlas(SdfAtlas5x7* atlas) noexcept {
    // No GL work here either. The atlas is shared across the
    // engine — Engine's GlState owns the bytes + the GL texture,
    // and the renderer just borrows the pointer so it can bind the
    // texture per frame and call ensureGlUploaded() lazily.
    sdfAtlas_ = atlas;
}

void AerodromeRenderer::detach() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // See TileRenderer::detach(). Zero handles, do NOT glDelete*
    // because the EGL context is about to die.
    handles_.symProg      = 0u;
    handles_.symVao       = 0u;
    handles_.symVbo       = 0u;
    handles_.labelProg    = 0u;
    handles_.labelVao     = 0u;
    handles_.labelVbo     = 0u;
    handles_.symPosLoc    = -2;
    handles_.symCornerLoc = -2;
    handles_.symColorLoc  = -2;
    handles_.symShowHLoc  = -2;
    handles_.labelPosLoc   = -2;
    handles_.labelLocalLoc = -2;
    handles_.labelUvOffLoc = -2;
    handles_.labelSampLoc  = -2;
#endif
}

bool AerodromeRenderer::drawFrame(const Camera& camera) noexcept {
    lastVisibleCount_ = 0;
    if (store_ == nullptr || store_->empty()) return true;

    // Zoom-adaptive: skip the layer entirely below kZoomSkipOverlay.
    if (camera.zoom < kZoomSkipOverlay) return true;

    const aviation::geometry::Bounds<double> bbox = camera.visibleBbox();
    store_->visibleIds(bbox, adIds_);
    if (adIds_.empty()) return true;

    // Defensive cap at kMaxVisibleAerodromes.
    if (adIds_.size() > AerodromeStore::kMaxVisibleAerodromes) {
        adIds_.resize(AerodromeStore::kMaxVisibleAerodromes);
    }
    lastVisibleCount_ = static_cast<std::uint32_t>(adIds_.size());

#if !defined(AVIATION_HOST_BUILD)
    if (!ensureGlResources()) return false;

    static std::uint32_t frameCounter = 0;
    const bool debugThisFrame = (frameCounter++ % kDebugLogEveryNthFrame) == 0;
    if (debugThisFrame) {
        __android_log_print(ANDROID_LOG_INFO, "AerodromeRenderer",
            "drawFrame: zoom=%.2f visible=%zu", camera.zoom, adIds_.size());
    }
    // Symbols first (opaque, blending off), then labels on top
    // (blending on, transparent off-pixels).
    drawSymbols(camera, adIds_, debugThisFrame);
    drawLabels (camera, adIds_, debugThisFrame);
#else
    (void)camera; // host: no GL work
#endif

    return true;
}

#if !defined(AVIATION_HOST_BUILD)

namespace {

// 6-vertex quad layout (two triangles). Re-uploaded per record via
// glBufferSubData into the symbol VBO.
constexpr GLsizei kQuadVerts = 6;

// ---------------------------------------------------------------------------
// Procedural tick-circle shader.
//
// Single fragment shader, no per-vertex branching. Input is
// `v_corner` in [-0.5, +0.5]^2 — the quad spans the symbol's full
// 40x40 px on-screen footprint. The shader builds:
//   * a blue circle (radius 0.30 of the half-quad)
//   * a 1-px black ring around the circle
//   * four axis-aligned ticks (top, right, bottom, left), each a
//     rectangle of half-thickness 0.06 and total length 0.20,
//     blue with their own black ring
//   * a white diagonal strikethrough (~1.5 px wide)
//
// All branching is replaced with arithmetic primitives (step,
// smoothstep, mix, max). The only control-flow statement is a
// `discard` for off-shape pixels — early-exit, not a value branch.
// ---------------------------------------------------------------------------
constexpr const char* kSymbolVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "in vec2 a_corner;\n"
    "out vec2 v_corner;\n"
    "void main() {\n"
    "    v_corner = a_corner;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

constexpr const char* kSymbolFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "// u_color replaces the previous hard-coded u_blue. The CPU side\n"
    "// picks blue (60,160,255) for AD records and green (0,220,100)\n"
    "// for HP records and uploads once per quad draw. The ring/black\n"
    "// u_black and the diagonal-strike u_white stay the same.\n"
    "uniform vec3 u_color;\n"
    "uniform vec4 u_black;\n"
    "uniform vec4 u_white;\n"
    "// 0.0 for AD (no letter), 1.0 for HP (draw a white \"H\" inside\n"
    "// the circle). The H is built procedurally from two verticals\n"
    "// and a horizontal crossbar — same arithmetic-primitive style\n"
    "// as the tick marks. u_showH multiplies the H mask so an AD\n"
    "// (u_showH=0) gets no H fragments.\n"
    "uniform float u_showH;\n"
    "in vec2 v_corner;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    const float R         = 0.30;\n"
    "    const float thk       = 0.06;\n"
    "    const float len       = 0.10;\n"
    "    const float ring      = 0.012;\n"
    "    const float diagHalf  = 0.022;\n"
    "    const float eps       = 0.0015;\n"
    "    // H-glyph geometry, in the same [-0.5, +0.5] quad coords as\n"
    "    // the circle. The H sits inside the inner circle (r < 0.18)\n"
    "    // so it never collides with the ring or the diagonal strike.\n"
    "    // Two verticals at x = ±0.10, height 0.32 (from y=-0.16 to\n"
    "    // y=+0.16), thickness 0.05. A crossbar at y=0, from\n"
    "    // x=-0.075 to x=+0.075, thickness 0.04. Pixels covered by\n"
    "    // the H are painted white; the surrounding green ring shows\n"
    "    // through everywhere else.\n"
    "    const float hHalfW   = 0.075;\n"
    "    const float hHalfH   = 0.16;\n"
    "    const float hBarHalf = 0.02;\n"
    "    const float hThk     = 0.025;\n"
    "    vec2 v = v_corner;\n"
    "    float r = length(v);\n"
    "    float circleIn   = 1.0 - smoothstep(R - eps, R + eps, r);\n"
    "    float circleRing = smoothstep(R - eps, R + eps, r)\n"
    "                     * (1.0 - smoothstep(R + ring, R + ring + eps, r));\n"
    "    float topIn    = step(R - v.y, 0.0) * step(v.y - (R + 2.0*len), 0.0) * step(abs(v.x) - thk, 0.0);\n"
    "    vec2 vR = vec2(v.y, v.x);\n"
    "    float rightIn  = step(R - vR.y, 0.0) * step(vR.y - (R + 2.0*len), 0.0) * step(abs(vR.x) - thk, 0.0);\n"
    "    vec2 vB = vec2(v.x, -v.y);\n"
    "    float bottomIn = step(R - vB.y, 0.0) * step(vB.y - (R + 2.0*len), 0.0) * step(abs(vB.x) - thk, 0.0);\n"
    "    vec2 vL = vec2(v.y, -v.x);\n"
    "    float leftIn   = step(R - vL.y, 0.0) * step(vL.y - (R + 2.0*len), 0.0) * step(abs(vL.x) - thk, 0.0);\n"
    "    float allTickIn = max(max(topIn, rightIn), max(bottomIn, leftIn));\n"
    "    float topRing    = step((R - ring) - v.y, 0.0) * step(v.y - (R + 2.0*len + ring), 0.0) * step(abs(v.x) - (thk + ring), 0.0) - topIn;\n"
    "    float rightRing  = step((R - ring) - vR.y, 0.0) * step(vR.y - (R + 2.0*len + ring), 0.0) * step(abs(vR.x) - (thk + ring), 0.0) - rightIn;\n"
    "    float bottomRing = step((R - ring) - vB.y, 0.0) * step(vB.y - (R + 2.0*len + ring), 0.0) * step(abs(vB.x) - (thk + ring), 0.0) - bottomIn;\n"
    "    float leftRing   = step((R - ring) - vL.y, 0.0) * step(vL.y - (R + 2.0*len + ring), 0.0) * step(abs(vL.x) - (thk + ring), 0.0) - leftIn;\n"
    "    float allTickRing = max(max(max(topRing, rightRing), max(bottomRing, leftRing)), 0.0);\n"
    "    float diagDist = abs(v.x + v.y) * 0.70710678;\n"
    "    float diagMask = 1.0 - smoothstep(diagHalf - eps, diagHalf + eps, diagDist);\n"
    "    // H glyph: left vertical | right vertical | crossbar.\n"
    "    float hLeft   = step(hHalfW - v.x, 0.0) * step(v.x - (hHalfW + hThk), 0.0) * step(abs(v.y) - hHalfH, 0.0);\n"
    "    float hRight  = step((hHalfW + hThk) - v.x, 0.0) * step(v.x - (2.0*hHalfW + hThk), 0.0) * step(abs(v.y) - hHalfH, 0.0);\n"
    "    float hBar    = step(hBarHalf - v.y, 0.0) * step(v.y - (hBarHalf + hThk), 0.0) * step(abs(v.x) - (hHalfW + hThk), 0.0);\n"
    "    float hMask   = (hLeft + hRight + hBar) * u_showH;\n"
    "    // The H should sit on top of the body but under the ring\n"
    "    // outline (so a thick ring is still visible). We achieve\n"
    "    // this by clamping the H mask to the inner-circle region.\n"
    "    hMask = hMask * circleIn;\n"
    "    float colorMask  = max(circleIn, allTickIn);\n"
    "    float blackMask  = max(circleRing, allTickRing);\n"
    "    float diagWhite  = diagMask * circleIn;\n"
    "    // Final RGB: start from the per-record colour (u_color),\n"
    "    // mix to black where the ring shows, mix to white where\n"
    "    // the diagonal strike OR the H letter shows. The H takes\n"
    "    // priority over the strike — letters are more important\n"
    "    // than the strike for legibility.\n"
    "    float ringWeight = smoothstep(0.4, 0.6, blackMask);\n"
    "    vec3  baseRGB    = mix(u_color, u_black.rgb, ringWeight);\n"
    "    vec3  rgb        = mix(baseRGB, u_white.rgb, max(diagWhite, hMask));\n"
    "    float a = max(colorMask, max(blackMask, max(diagWhite, hMask)));\n"
    "    if (a < 0.01) discard;\n"
    "    fragColor = vec4(rgb, a);\n"
    "}\n";

// ---------------------------------------------------------------------------
// SDF-sampling label shader (Phase 2 follow-up).
//
// One quad per character (kLabelCellPx x kLabelCellPx on screen).
// The vertex shader passes three things to the fragment shader:
//   * v_local  — local (u, v) within the cell, [0, 1]^2. Used by
//                the fragment to look up the right pixel of the
//                SDF texture.
//   * v_uvoff  — the top-left UV offset of this character's cell
//                in the 16x16 atlas cell grid. Set as a per-char
//                uniform (glUniform2f(labelUvOffLoc, u, v)) so one
//                quad's worth of vertex data can be re-used across
//                every character (no per-glyph re-upload of UVs).
//
// The fragment shader combines the two:
//   uv = v_uvoff + v_local * (16.0 / 256.0)
//
// The atlas is 256x256 RGBA8. Per-pixel format (matches
// app/scripts/sdf_atlas_gen.py):
//   R = 255 if the pixel is inside a glyph body, 0 otherwise
//   A = clamped unsigned distance magnitude, 0 at the glyph edge,
//       255 at the cell-pixel farthest from any edge in the 16x16
//       cell that pixel lives in. The 8-bit alpha is a global
//       max-normalised chamfer distance (Danielsson 1980, 2-pass,
//       8-neighbour, cardinal weight 3 / diagonal weight 4).
//
// Classification:
//   R > 0.5  -> inside the glyph body, paint white (and we're done)
//   R < 0.5 && A > 0  -> outline ring. We use A to determine how
//                         "ringy" the pixel is. A threshold of 64
//                         (≈25% of full distance) gives a clean
//                         1-cell-pixel ring around the body. Pixels
//                         with A between 64 and 128 (1 to 2 chamfer
//                         units from the edge) get a soft transition
//                         (interior side) — see the mix() at the
//                         bottom.
//   R < 0.5 && A == 0  -> far outside, discard
//
// The alpha is uint8; we divide by 255 to get a 0..1 normalized
// distance, then smoothstep() to make the edge antialiased.
// kSdfWidth = 1.0 / 255.0 controls the AA width: 1 unit = 1/255 of
// the cell, which on a 24-px cell is ~0.094 px — sub-pixel
// (essentially a hard edge). At higher zoom levels the cell grows
// and 1/255 of it becomes a visible-but-tiny AA band, which is
// the whole point: crisp at any zoom.
// ---------------------------------------------------------------------------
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
    "uniform vec2      u_uvoff;   // top-left UV of this char's cell\n"
    "in vec2 v_local;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    // The atlas is 256x256 = 16x16 cells of 16x16 px each.\n"
    "    // Within a cell, the glyph body occupies cols 5..9 (5 px)\n"
    "    // and rows 4..10 (7 px) — the rest is blank margin. The\n"
    "    // outline ring extends 1 cardinal step outside the body,\n"
    "    // so the body+outline bounding box is cols 4..10 (7 px)\n"
    "    // by rows 3..11 (9 px). We sample a 7-wide sub-region of\n"
    "    // the cell (so the outline fits inside the screen quad —\n"
    "    // previously the shader sampled only the 5-px body and\n"
    "    // the outline leaked past the quad bounds) and the full\n"
    "    // 16-tall cell vertically (so 1 atlas pixel = 1.5 screen\n"
    "    // pixels in BOTH directions, giving an unstretched\n"
    "    // outline ring). All four values are in atlas-UV space\n"
    "    // (0..1 across the 256-px atlas).\n"
    "    const float kSubU0 = 4.0 / 256.0;  // sub-region left edge\n"
    "    const float kSubU  = 7.0 / 256.0;  // sub-region width\n"
    "    const float kSubV0 = 0.0;          // full cell vertically\n"
    "    const float kSubV  = 16.0 / 256.0; // full cell height\n"
    "    // The atlas's image-space y=0 is the TOP of the cell (the\n"
    "    // blank 4-row top margin sits there), and the body fills\n"
    "    // rows 4..10. The screen quad's v_local.y=0 is the BOTTOM\n"
    "    // of the cell, so we flip the V axis to keep the glyph\n"
    "    // right-side up: v_local.y=1 (top of screen) samples\n"
    "    // u_uvoff.y + kSubV0 (top of cell in atlas space),\n"
    "    // v_local.y=0 (bottom of screen) samples the bottom of\n"
    "    // the cell.\n"
    "    vec2 uv = u_uvoff + vec2(kSubU0 + v_local.x * kSubU,\n"
    "                             kSubV0 + (1.0 - v_local.y) * kSubV);\n"
    "    vec4 s  = texture(u_sdf, uv);\n"
    "    // s.r is 0 or 1 (binary inside/outside mask).\n"
    "    // s.a is 0..1 — the global-max-normalised chamfer distance\n"
    "    // (max_d=8 in the pre-baked atlas, so 1 chamfer unit =\n"
    "    // 1/8 of max = 31/255 = 0.122 in texture space).\n"
    "    float inside = step(0.5, s.r);\n"
    "    if (inside > 0.5) {\n"
    "        fragColor = vec4(1.0, 1.0, 1.0, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    // Outline ring: a uniform 1-cell-pixel-thick black halo\n"
    "    // around the body. The chamfer transform uses cardinal\n"
    "    // weight 3 / diagonal weight 4, so the discrete distance\n"
    "    // values just outside the body are d=3 (one cardinal\n"
    "    // step) at 0.375 of max_d=8, then d=4 (diagonal) at\n"
    "    // 0.5, d=6 (two cardinal) at 0.75, d=7 (mixed) at 0.875.\n"
    "    // smoothstep(0.5, 0.625) keeps both 1-step rings at full\n"
    "    // alpha and discards everything from 2 steps out — a\n"
    "    // 1-cell-thick outline (about 1.5 screen pixels at the\n"
    "    // current 7.5-px-wide char quad) that is the same\n"
    "    // thickness on cardinal edges and diagonal corners.\n"
    "    float dist01 = s.a;\n"
    "    float ringMask = 1.0 - smoothstep(0.375, 0.5, dist01);\n"
    "    if (ringMask < 0.01) { discard; }\n"
    "    fragColor = vec4(0.0, 0.0, 0.0, ringMask);\n"
    "}\n";

// ---------------------------------------------------------------------------
// compileProgram.
// ---------------------------------------------------------------------------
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
} // close compileProgram

} // namespace

bool AerodromeRenderer::ensureGlResources() noexcept {
    if (handles_.symProg != 0u && handles_.labelProg != 0u &&
        handles_.symVao != 0u && handles_.symVbo != 0u &&
        handles_.labelVao != 0u && handles_.labelVbo != 0u) {
        return true;
    }

    // (1) Procedural symbol program.
    if (handles_.symProg == 0u) {
        handles_.symProg = compileProgram(kSymbolVertexSrc, kSymbolFragmentSrc);
        if (handles_.symProg == 0u) return false;
        handles_.symPosLoc    = glGetAttribLocation(handles_.symProg, "a_pos");
        handles_.symCornerLoc = glGetAttribLocation(handles_.symProg, "a_corner");
        handles_.symColorLoc  = glGetUniformLocation(handles_.symProg, "u_color");
        handles_.symShowHLoc  = glGetUniformLocation(handles_.symProg, "u_showH");
    }

    // (2) Symbol VAO + VBO.
    if (handles_.symVbo == 0u) glGenBuffers(1, &handles_.symVbo);
    if (handles_.symVao == 0u) glGenVertexArrays(1, &handles_.symVao);
    if (handles_.symVbo == 0u || handles_.symVao == 0u) return false;
    glBindVertexArray(handles_.symVao);
    glBindBuffer(GL_ARRAY_BUFFER, handles_.symVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 kQuadVerts * 4 * sizeof(float),
                 nullptr, GL_DYNAMIC_DRAW);
    if (handles_.symPosLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(handles_.symPosLoc));
        glVertexAttribPointer(static_cast<GLuint>(handles_.symPosLoc),
                              2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    if (handles_.symCornerLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(handles_.symCornerLoc));
        glVertexAttribPointer(static_cast<GLuint>(handles_.symCornerLoc),
                              2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(2 * sizeof(float)));
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    // (3) SDF-sampling label program.
    if (handles_.labelProg == 0u) {
        handles_.labelProg = compileProgram(kLabelVertexSrc, kLabelFragmentSrc);
        if (handles_.labelProg == 0u) return false;
        handles_.labelPosLoc   = glGetAttribLocation(handles_.labelProg, "a_pos");
        handles_.labelLocalLoc = glGetAttribLocation(handles_.labelProg, "a_local");
        handles_.labelSampLoc  = glGetUniformLocation(handles_.labelProg, "u_sdf");
        handles_.labelUvOffLoc = glGetUniformLocation(handles_.labelProg, "u_uvoff");
    }

    // (4) Label VAO + VBO. Per-character quad = 6 verts * 4 floats
    //     (a_pos.xy, a_local.uv) = 24 floats = 96 B. The per-
    //     character atlas cell offset is a uniform (labelUvOffLoc),
    //     not an attribute, so the VBO layout is unchanged from
    //     the procedural-glyph path. One quad is uploaded at a
    //     time via glBufferSubData.
    if (handles_.labelVbo == 0u) glGenBuffers(1, &handles_.labelVbo);
    if (handles_.labelVao == 0u) glGenVertexArrays(1, &handles_.labelVao);
    if (handles_.labelVbo == 0u || handles_.labelVao == 0u) return false;
    glBindVertexArray(handles_.labelVao);
    glBindBuffer(GL_ARRAY_BUFFER, handles_.labelVbo);
    glBufferData(GL_ARRAY_BUFFER, 6 * 4 * sizeof(float), nullptr,
                 GL_DYNAMIC_DRAW);
    if (handles_.labelPosLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(handles_.labelPosLoc));
        glVertexAttribPointer(static_cast<GLuint>(handles_.labelPosLoc),
                              2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    if (handles_.labelLocalLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(handles_.labelLocalLoc));
        glVertexAttribPointer(static_cast<GLuint>(handles_.labelLocalLoc),
                              2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(2 * sizeof(float)));
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

void AerodromeRenderer::drawSymbols(const Camera& camera,
                                    const std::vector<std::uint32_t>& ids,
                                    bool debug) noexcept {
    if (handles_.symProg == 0u || ids.empty()) return;
    if (handles_.symVao == 0u || handles_.symVbo == 0u) return;
    if (handles_.symPosLoc < 0 || handles_.symCornerLoc < 0) return;

    const float vpW = static_cast<float>(camera.width  > 0u ? camera.width  : 1u);
    const float vpH = static_cast<float>(camera.height > 0u ? camera.height : 1u);
    const float halfClipW = kSymbolPx * 0.5f / (vpW * 0.5f);
    const float halfClipH = kSymbolPx * 0.5f / (vpH * 0.5f);

    if (debug) {
        __android_log_print(ANDROID_LOG_INFO, "AerodromeRenderer",
            "drawSymbols: n=%zu vpW=%.0f vpH=%.0f halfClipW=%.4f halfClipH=%.4f",
            ids.size(), vpW, vpH, halfClipW, halfClipH);
    }

    glUseProgram(handles_.symProg);
    // u_black + u_white stay constant per program, set once.
    const GLint blackLoc = glGetUniformLocation(handles_.symProg, "u_black");
    const GLint whiteLoc = glGetUniformLocation(handles_.symProg, "u_white");
    if (blackLoc >= 0) glUniform4f(blackLoc, 0.00f, 0.00f, 0.00f, 1.0f);
    if (whiteLoc >= 0) glUniform4f(whiteLoc, 1.00f, 1.00f, 1.00f, 1.0f);
    // u_color + u_showH are per-record — set inside the draw loop.
    const GLint colorLoc = handles_.symColorLoc >= 0
        ? handles_.symColorLoc
        : glGetUniformLocation(handles_.symProg, "u_color");
    const GLint showHLoc = handles_.symShowHLoc >= 0
        ? handles_.symShowHLoc
        : glGetUniformLocation(handles_.symProg, "u_showH");

    glBindVertexArray(handles_.symVao);
    glBindBuffer(GL_ARRAY_BUFFER, handles_.symVbo);

    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto& rec = store_->record(ids[i]);
        // Per-record colour + H-letter flag. aerodromeColor() returns
        // blue for AD, green for HP; the renderer consumes the RGB
        // and the showH flag (set from the type field). The previous
        // implementation uploaded a single fixed blue per frame, so
        // AD and HP looked identical — the per-record uniform is the
        // smallest change that lets the shader pick the right colour
        // and draw the H for helistops.
        const Rgba8 col = aerodromeColor(rec.type);
        if (colorLoc >= 0) {
            glUniform3f(colorLoc,
                col.r / 255.0f,
                col.g / 255.0f,
                col.b / 255.0f);
        }
        if (showHLoc >= 0) {
            // "HP" is the only helistop type — exact match (the
            // parser writes either "AD" or "HP" with NUL pad).
            const float showH = (rec.type[0] == 'H' && rec.type[1] == 'P')
                ? 1.0f : 0.0f;
            glUniform1f(showHLoc, showH);
        }
        double cx = 0.0, cy = 0.0;
        camera.worldToClip(rec.latDD, rec.lonDD, cx, cy);
        const float fcx = static_cast<float>(cx);
        const float fcy = static_cast<float>(cy);

        const float lx = fcx - halfClipW;
        const float rx = fcx + halfClipW;
        const float ly = fcy - halfClipH;
        const float ry = fcy + halfClipH;
        const float verts[6 * 4] = {
            lx, ly, -0.5f, -0.5f,
            rx, ly,  0.5f, -0.5f,
            lx, ry, -0.5f,  0.5f,
            lx, ry, -0.5f,  0.5f,
            rx, ly,  0.5f, -0.5f,
            rx, ry,  0.5f,  0.5f,
        };
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
        glDrawArrays(GL_TRIANGLES, 0, kQuadVerts);
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void AerodromeRenderer::drawLabels(const Camera& camera,
                                   const std::vector<std::uint32_t>& ids,
                                   bool debug) noexcept {
    if (handles_.labelProg == 0u || ids.empty()) return;
    if (handles_.labelVao == 0u || handles_.labelVbo == 0u) return;
    if (handles_.labelPosLoc < 0 || handles_.labelLocalLoc < 0) return;
    if (handles_.labelSampLoc < 0 || handles_.labelUvOffLoc < 0) return;
    // SDF label path needs the atlas to be uploaded before drawing.
    // ensureGlUploaded() handles both first-time upload (when
    // haveData_=true and textureId_=0) and re-upload (after a
    // fresh setData with new bytes), and is idempotent. We
    // deliberately do NOT pre-check isReady() here — after a
    // fresh setData the ready_ flag is false until the GL thread
    // runs ensureGlUploaded(). Letting ensureGlUploaded() do the
    // upload means the first drawFrame after the worker thread
    // drains pendingSdfAtlas_ picks up the texture.
    if (sdfAtlas_ == nullptr || !sdfAtlas_->ensureGlUploaded()) return;

    // Enable alpha blending so the SDF outline ring's per-pixel alpha
    // (ringMask) antialiases correctly against the underlying tile +
    // airspace + obstacle pixels. The white interior fragments are
    // alpha=1.0 so blending is a no-op for them; the outline ring
    // fragments are alpha<1.0 only at the AA band, so the result is
    // crisp at any zoom.
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float vpW = static_cast<float>(camera.width  > 0u ? camera.width  : 1u);
    const float vpH = static_cast<float>(camera.height > 0u ? camera.height : 1u);
    const float pxToClipX = 2.0f / vpW;
    const float pxToClipY = 2.0f / vpH;
    // Per-character quad is kLabelCharPx wide (7/16 of the cell,
    // sampling 5-px body + 1-px outline on each side) and
    // kLabelCellPx tall. The body+outline is centred vertically
    // in the cell, so the top/bottom 3.5 atlas-pixels of margin
    // land in the quad's blank top/bottom regions and discard.
    const float halfClipW = kLabelCharPx * 0.5f * pxToClipX;
    const float halfClipH = kLabelCellPx * 0.5f * pxToClipY;
    // Step per character = body width + 1-px gap. Converted to
    // clip space for the horizontal-centring math below.
    const float charStepClipX = (kLabelCharPx + kLabelCharSpacingPx) * pxToClipX;

    glUseProgram(handles_.labelProg);

    // Bind the SDF texture to unit 0. The label program reads one
    // sampler (u_sdf). Activating the texture unit and binding is
    // idempotent and is cheaper than caching the GL state in the
    // renderer.
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sdfAtlas_->textureId());
    glUniform1i(handles_.labelSampLoc, 0);

    if (debug) {
        __android_log_print(ANDROID_LOG_INFO, "AerodromeRenderer",
            "drawLabels: n=%zu atlas=%u posLoc=%d localLoc=%d uvoffLoc=%d",
            ids.size(), sdfAtlas_->textureId(),
            handles_.labelPosLoc, handles_.labelLocalLoc,
            handles_.labelUvOffLoc);
    }

    glBindVertexArray(handles_.labelVao);
    glBindBuffer(GL_ARRAY_BUFFER, handles_.labelVbo);

    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto& rec = store_->record(ids[i]);
        double cx = 0.0, cy = 0.0;
        camera.worldToClip(rec.latDD, rec.lonDD, cx, cy);
        const float fcx = static_cast<float>(cx);
        const float fcy = static_cast<float>(cy);
        // baselineY is the cell centre. The cell extends ±halfH
        // around it. kLabelOffsetPxY=30 puts the cell centre well
        // above the symbol top (which is at fcy + 20*pxToClipY).
        const float baselineY = fcy + kLabelOffsetPxY * pxToClipY;

        // Label text: ICAO if non-empty, else first 4 chars of name.
        const char* icao = rec.icao;
        std::size_t icaoLen = 0;
        while (icaoLen < sizeof(rec.icao) && icao[icaoLen] != '\0') ++icaoLen;
        const char* text = icao;
        std::size_t textLen = icaoLen;
        if (textLen == 0) {
            text = rec.name;
            textLen = 0;
            while (textLen < sizeof(rec.name) && text[textLen] != '\0') ++textLen;
            if (textLen > 4) textLen = 4;
        }
        if (textLen == 0) continue;

        if (debug && i == 0) {
            __android_log_print(ANDROID_LOG_INFO, "AerodromeRenderer",
                "  label[%zu]: icao='%s' clip=(%.3f,%.3f) baselineY=%.3f",
                i, rec.icao, fcx, fcy, baselineY);
        }

        for (std::size_t c = 0; c < textLen; ++c) {
            // Per-character atlas cell offset. uvOffsetForChar
            // returns the top-left corner of the 16x16 cell in
            // 0..1 atlas UVs; the shader samples the body region
            // of that cell (4..11 of 16 = body rows 4..10).
            float uOff = 0.0f, vOff = 0.0f;
            sdfAtlas_->uvOffsetForChar(text[c], uOff, vOff);
            glUniform2f(handles_.labelUvOffLoc, uOff, vOff);

            // Centre the label horizontally on the symbol. Each
            // char is kLabelCharPx wide + kLabelCharSpacingPx gap,
            // and the centre of the text is at (textLen-1)/2 chars
            // from the leftmost char.
            const float charCenterX = fcx +
                (static_cast<float>(c) -
                 (static_cast<float>(textLen) - 1.0f) * 0.5f) *
                charStepClipX;

            const float lx = charCenterX - halfClipW;
            const float rx = charCenterX + halfClipW;
            const float ly = baselineY - halfClipH;
            const float ry = baselineY + halfClipH;

            if (debug && i == 0 && c == 0) {
                __android_log_print(ANDROID_LOG_INFO, "AerodromeRenderer",
                    "  char[0]: uvoff=(%.4f,%.4f) quad=(%.3f,%.3f)-(%.3f,%.3f)",
                    uOff, vOff, lx, ly, rx, ry);
            }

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
