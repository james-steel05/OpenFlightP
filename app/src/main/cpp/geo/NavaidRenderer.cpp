// NavaidRenderer.cpp — per-frame VOR/DME/NDB compass-rose overlay draw
//                       (Phase E)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)
//
// Mirror of AerodromeRenderer's drawFrame pipeline (Phase 2 VFR chart
// styling + Phase 2 follow-up SDF label path). Differences:
//   * the procedural symbol is a VFR-style compass rose (dark-blue
//     ring with 36 tick marks, inner white disc, centre hexagon-and-
//     dot for VOR/DME or filled dot for NDB) instead of the
//     aerodrome's tick-circle;
//   * the symbol is 80x80 px on screen (vs 40x40 for aerodrome), so
//     VOR roses are readable at typical zoom without obscuring the
//     identifier label above them;
//   * the label is the navaid Ident (e.g. "JSV") — the same SDF atlas
//     is reused, so the label shader source is duplicated verbatim
//     from AerodromeRenderer (KEEP IN SYNC).

#include "geo/NavaidRenderer.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "geometry/Quadtree.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::geo {

namespace {

// Zoom-adaptive cull. VORs are useful for orientation even at low
// zoom (they're reference points like VOR radials on a VFR chart),
// so we draw them slightly lower than the aerodrome threshold of
// 6.0 — but not at the world view (zoom 1-4) where they'd pollute
// the layer with hundreds of off-screen tiles.
constexpr double kZoomSkipNavaids = 10.0;

// Per-frame log throttle. Once per second is enough.
constexpr std::uint32_t kDebugLogEveryNthFrame = 60;

// Constant on-screen pixel size of the rose. 160 px is the full
// rose span (doubled from the original 80 px — the rose is now
// clearly readable at typical zoom levels). The label baseline
// is offset above the top of the symbol by kLabelOffsetPxY.
constexpr float kRosePx = 240.0f;

// Label baseline offset above the symbol centre, in screen pixels.
// The rose spans ±80 px (kRosePx/2). The label glyph cell is 16 px
// tall, scaled to kLabelCellPx on screen; the actual text is at
// cell rows 4..10. With kLabelOffsetPxY = 104 the entire label
// clears the rose's top edge (same 24 px clearance as the 80 px
// rose, just doubled).
constexpr float kLabelOffsetPxY = 144.0f;

// On-screen cell size for the SDF label. Same as the aerodrome
// path so the label text reads consistently across layers.
constexpr float kLabelCellPx      = 24.0f;
constexpr float kLabelCharPx      = kLabelCellPx * (7.0f / 16.0f);
constexpr float kLabelCharSpacingPx = 1.0f;  // 1 px gap between chars

} // namespace

NavaidRenderer::NavaidRenderer() noexcept {
    // Reserve the per-frame id buffer once; the per-frame draw loop
    // never re-allocates.
    navaidIds_.reserve(NavaidStore::kMaxVisibleNavaids);
}

NavaidRenderer::~NavaidRenderer() noexcept = default;

void NavaidRenderer::attach(NavaidStore* store) noexcept {
    // No GL work here. attach() is invoked from the JNI worker
    // thread and the EGL context is NOT current there. All GL
    // resources are built lazily on the GL thread from
    // ensureGlResources().
    store_ = store;
}

void NavaidRenderer::attachSdfAtlas(SdfAtlas5x7* atlas) noexcept {
    // No GL work here either. See AerodromeRenderer's contract.
    sdfAtlas_ = atlas;
}

void NavaidRenderer::detach() noexcept {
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
    handles_.symTypeLoc   = -2;
    handles_.labelPosLoc   = -2;
    handles_.labelLocalLoc = -2;
    handles_.labelUvOffLoc = -2;
    handles_.labelSampLoc  = -2;
#endif
}

bool NavaidRenderer::drawFrame(const Camera& camera) noexcept {
    lastVisibleCount_ = 0;
    if (store_ == nullptr || store_->empty()) return true;

    // Zoom-adaptive: skip the layer entirely below kZoomSkipNavaids.
    if (camera.zoom < kZoomSkipNavaids) return true;

    const aviation::geometry::Bounds<double> bbox = camera.visibleBbox();
    store_->visibleIds(bbox, navaidIds_);
    if (navaidIds_.empty()) return true;

    // Defensive cap at kMaxVisibleNavaids.
    if (navaidIds_.size() > NavaidStore::kMaxVisibleNavaids) {
        navaidIds_.resize(NavaidStore::kMaxVisibleNavaids);
    }
    lastVisibleCount_ = static_cast<std::uint32_t>(navaidIds_.size());

#if !defined(AVIATION_HOST_BUILD)
    if (!ensureGlResources()) return false;

    static std::uint32_t frameCounter = 0;
    const bool debugThisFrame = (frameCounter++ % kDebugLogEveryNthFrame) == 0;
    if (debugThisFrame) {
        __android_log_print(ANDROID_LOG_INFO, "NavaidRenderer",
            "drawFrame: zoom=%.2f visible=%zu", camera.zoom, navaidIds_.size());
    }
    drawRose  (camera, navaidIds_, debugThisFrame);
    drawLabels(camera, navaidIds_, debugThisFrame);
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
// Procedural compass-rose shader (Phase E).
//
// Single fragment shader, no per-vertex branching. Input is
// `v_corner` in [-1, +1]^2 — the C++ side sets the corner
// attribute to ±1 at the quad vertices, so length(v_corner)
// equals 1.0 at the edge midpoints and sqrt(2) at the corners.
// The shader builds (all r values are in v_corner space, where
// the quad spans [-1, +1]^2):
//   * a THIN dark-blue outer ring (r in [0.82, 0.85], only
//     0.03 thick) pushed to the outer edge of the rose
//   * 36 tick marks every 10° inside the ring (r in [0.72, 0.80])
//   * a North needle at the 90° mark in math convention
//     (atan(v.y, v.x) = 90° = +y axis = top of screen = North):
//       - LINE: a thin radial wedge from the centre (r=0) to
//         the ring's INNER edge (r=0.82), half-angle 1.5°.
//         Replaces the 90° tick. The line stops at the ring's
//         inner edge so the ring stays unbroken — the line + ring
//         form a clean 'T' at the top, not a tall rectangle.
//       - ARROWHEAD: a filled isosceles triangle outside the
//         ring, base at y=0.88, tip at y=0.99, half-base width
//         0.025 (matches the line wedge width at the ring so
//         line + arrow form a uniform column). Points outward
//         along the +y axis (= North).
//   * an inner white disc (r < 0.20)
//   * a centre hexagon (VOR/DME convention) at r < 0.20, or a
//     filled disc (NDB convention) at r < 0.16
//   * a tiny white centre dot (r < 0.08)
//
// The North needle replaces the 90° tick and seamlessly extends
// it through the ring to the arrow. The line and ring are the
// same dark blue so they blend at the North mark; the arrow is
// outside the ring so it reads as a distinct triangle.
//
// The u_type uniform (0 = VOR/DME, 1 = NDB) selects between the
// hexagon and the filled-disc centre. Cardinal-tick marks (every
// 90°, length 0.08) are slightly longer than the intercardinal
// ticks (every 30°, length 0.04) so the rose reads as a
// navigational reference, not a clock face. The 90° tick is
// suppressed where the North needle overlaps it.
//
// Rotation: in Track-Up mode, the entire quad rotates with the
// map because Camera::worldToClip applies headingOffsetRad to
// the quad centre and the quad corners are placed axis-aligned
// in clip space. The Ident label and all rose features rotate
// together as a single unit. The North needle always points to
// world-north on screen.
// ---------------------------------------------------------------------------
constexpr const char* kRoseVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "in vec2 a_corner;\n"
    "out vec2 v_corner;\n"
    "void main() {\n"
    "    v_corner = a_corner;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

constexpr const char* kRoseFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec4 u_blue;\n"
    "uniform vec4 u_black;\n"
    "uniform vec4 u_white;\n"
    "uniform int  u_type;   // 0 = VOR/DME, 1 = NDB\n"
    "in vec2 v_corner;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    const float eps = 0.0015;\n"
    "    vec2  v = v_corner;\n"
    "    float r = length(v);\n"
    "    float angle = atan(v.y, v.x);    // -PI..PI\n"
    "    float degs  = degrees(angle);    // -180..180\n"
    "    if (degs < 0.0) degs += 360.0;   // 0..360\n"
    "    // Rose radius layout (v_corner space, quad spans [-1,+1]^2).\n"
    "    // The OUTER ring is THIN (0.03 thick) and pushed to the\n"
    "    // outer edge of the rose (r in [0.82, 0.85]) so the top\n"
    "    // arc reads as a thin line, not a thick horizontal band.\n"
    "    // The tick band is inside the ring (r in [0.72, 0.80]).\n"
    "    // A North needle (line + arrowhead) sits at the 90° mark\n"
    "    // in atan(v.y, v.x) convention (i.e. the +y axis = top of\n"
    "    // the screen = world North on this rose):\n"
    "    //   * the LINE is a thin radial wedge from the centre\n"
    "    //     (r=0) to the ring's outer edge (r=0.85), at angle\n"
    "    //     90°, half-angle 1.5° (3° wide). It replaces the 90°\n"
    "    //     tick and extends through the ring to the arrow.\n"
    "    //   * the ARROWHEAD is a filled isosceles triangle outside\n"
    "    //     the ring, base at y=0.88 (just above the ring's outer\n"
    "    //     edge at y=0.85 — leaves a 0.03 gap so the arrowhead\n"
    "    //     is visually distinct from the ring), tip at y=0.99\n"
    "    //     (just inside the quad edge at y=1.0). Half-base\n"
    "    //     width 0.06 (total width 0.12 at the base, tapering\n"
    "    //     to 0 at the tip).\n"
    "    const float ringInnerR = 0.835;\n"
    "    const float ringOuterR = 0.85;\n"
    "    const float tickOuterR = 0.825;\n"
    "    // Distance from the nearest 10° tick (modulo 10°). On\n"
    "    // cardinal axes (0, 90, 180, 270) and intercardinal axes\n"
    "    // (30, 60, 120, ...) we want a LONGER tick, so the\n"
    "    // intermediate 10° ticks are shorter.\n"
    "    float nearest10 = mod(degs + 5.0, 10.0) - 5.0;    // -5..5\n"
    "    float nearest30 = mod(degs + 15.0, 30.0) - 15.0;  // -15..15\n"
    "    float isCardinalOrInter = step(3.0, abs(nearest30)); // 0 on cardinals/intercardinals\n"
    "    float tickLen  = mix(0.12, 0.06, isCardinalOrInter);\n"
    "    // Tick mask: r in [tickOuterR - tickLen, tickOuterR],\n"
    "    // AND within 0.5° of a 10° tick boundary. The 90° tick is\n"
    "    // SUPPRESSED where the North needle overlaps it — the\n"
    "    // needle (line + arrow) is drawn on top of the same\n"
    "    // pixels anyway, but suppressing the tick keeps the\n"
    "    // SDF math clean (no double-counting).\n"
    "    float distFrom90 = min(abs(degs - 90.0), 360.0 - abs(degs - 90.0));\n"
    "    float isNorthTick = 1.0 - step(distFrom90, 1.5);  // 0 at 90° (suppressed)\n"
    "    float tickMask =\n"
    "        step(tickOuterR - tickLen - eps, r)\n"
    "      * (1.0 - step(tickOuterR, r))\n"
    "      * (1.0 - smoothstep(0.5, 0.7, abs(nearest10)))\n"
    "      * isNorthTick;\n"
    "    // Outer ring (r in [ringInnerR, ringOuterR]).\n"
    "    float ringMask =\n"
    "        step(ringInnerR, r) * (1.0 - step(ringOuterR + eps, r));\n"
    "    // North needle LINE — a thin UNIFORM-WIDTH strip from the\n"
    "    // centre (v.y=0) to the ring's INNER edge (v.y=ringInnerR),\n"
    "    // along the +y axis (world North). Half-width 0.010\n"
    "    // (total width 0.020, uniform along its length — does NOT\n"
    "    // fan out like a radial wedge). The strip stops at the\n"
    "    // ring's inner edge so the ring stays unbroken.\n"
    "    const float lineHalfW = 0.010;\n"
    "    float lineMask =\n"
    "        step(0.0, v.y)\n"
    "      * (1.0 - step(ringInnerR, v.y))\n"
    "      * (1.0 - step(lineHalfW, abs(v.x)));\n"
    "    // North needle ARROWHEAD — a filled isosceles triangle\n"
    "    // outside the ring, pointing outward at 0°. Base at\n"
    "    // y=ringOuterR=0.85 (on the ring outer edge), tip at\n"
    "    // y=0.98 (just inside the quad edge at y=1.0). Half-base\n"
    "    // width 0.04 (total width 0.08 at the base, tapering to\n"
    "    // 0 at the tip). The triangle is computed as three\n"
    "    // threshold tests (no branching):\n"
    "    //   y in [0.88, 0.99]  AND  |x| <= 0.06 * (0.99 - y) / 0.11\n"
    "    float arrowBaseY    = 0.88;                        // just above ring outer (0.85)\n"
    "    float arrowTipY     = 0.99;                        // just inside quad edge\n"
    "    float arrowHalfBase = 0.06;                        // WIDE — clearly visible as a triangle\n"
    "    float arrowHeight   = arrowTipY - arrowBaseY;     // 0.11\n"
    "    float arrowT        = (v.y - arrowBaseY) / arrowHeight;\n"
    "    float arrowHalfW    = arrowHalfBase * (1.0 - arrowT);\n"
    "    float arrowMask =\n"
    "        step(arrowBaseY, v.y)\n"
    "      * (1.0 - step(arrowTipY, v.y))\n"
    "      * (1.0 - step(arrowHalfW, abs(v.x)));\n"
    "    // Combine: ticks + ring + line + arrow, all blue.\n"
    "    float blueMask  = max(max(max(tickMask, ringMask), lineMask), arrowMask);\n"
    "    float blackRingMask = 0.0;\n"
    "    // Inner disc (white, r < 0.10).\n"
    "    float whiteDiscMask = 1.0 - smoothstep(0.10 - eps, 0.10 + eps, r);\n"
    "    // Centre shape — hexagon for VOR/DME, filled disc for NDB.\n"
    "    // The hexagon SDF uses a closed-form L-infinity on a\n"
    "    // rotated frame: max(|x| * 0.866 + |y| * 0.5, |y|).\n"
    "    // For u_type=0 (VOR/DME) we render the hexagon in blue.\n"
    "    // For u_type=1 (NDB) we render a solid blue disc.\n"
    "    float hexSdf = max(abs(v.x) * 0.866 + abs(v.y) * 0.5,\n"
    "                        abs(v.y)) - 0.10;\n"
    "    float hexMask  = (1.0 - smoothstep(-eps, eps, hexSdf))\n"
    "                   * (1.0 - step(0.5, float(u_type)));\n"
    "    float discMask = (1.0 - smoothstep(0.08 - eps, 0.08 + eps, r))\n"
    "                   * step(0.5, float(u_type));\n"
    "    float centreBlue = max(hexMask, discMask);\n"
    "    // Centre white dot at r < 0.04.\n"
    "    float centreWhite = 1.0 - smoothstep(0.04 - eps, 0.04 + eps, r);\n"
    "    // Compose: outer is dark-blue, ticks are dark-blue, ring\n"
    "    // outline is black, inner disc is white, centre is blue\n"
    "    // with white dot.\n"
    "    vec3 rgb;\n"
    "    if (centreWhite > 0.5) {\n"
    "        rgb = u_white.rgb;\n"
    "    } else if (centreBlue > 0.5) {\n"
    "        rgb = u_blue.rgb;\n"
    "    } else if (whiteDiscMask > 0.5) {\n"
    "        rgb = u_white.rgb;\n"
    "    } else if (blackRingMask > 0.5) {\n"
    "        rgb = u_black.rgb;\n"
    "    } else {\n"
    "        rgb = u_blue.rgb;\n"
    "    }\n"
    "    float a = max(max(max(blueMask, blackRingMask),\n"
    "                       max(whiteDiscMask, centreBlue)),\n"
    "                    centreWhite);\n"
    "    if (a < 0.01) discard;\n"
    "    fragColor = vec4(rgb, a);\n"
    "}\n";

// ---------------------------------------------------------------------------
// SDF-sampling label shader (Phase E).
//
// KEEP IN SYNC with AerodromeRenderer's kLabelVertexSrc / kLabelFragmentSrc.
// The shader source is duplicated here to keep the two renderers
// independent. A future refactor should lift the label shader to a
// shared header (see peaceful-tumbling-badger.md "Reuse note").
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
    "    const float kSubU0 = 4.0 / 256.0;  // sub-region left edge\n"
    "    const float kSubU  = 7.0 / 256.0;  // sub-region width\n"
    "    const float kSubV0 = 0.0;          // full cell vertically\n"
    "    const float kSubV  = 16.0 / 256.0; // full cell height\n"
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
// compileProgram (mirrors AerodromeRenderer's helper).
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

bool NavaidRenderer::ensureGlResources() noexcept {
    if (handles_.symProg != 0u && handles_.labelProg != 0u &&
        handles_.symVao != 0u && handles_.symVbo != 0u &&
        handles_.labelVao != 0u && handles_.labelVbo != 0u) {
        return true;
    }

    // (1) Procedural compass-rose symbol program.
    if (handles_.symProg == 0u) {
        handles_.symProg = compileProgram(kRoseVertexSrc, kRoseFragmentSrc);
        if (handles_.symProg == 0u) return false;
        handles_.symPosLoc    = glGetAttribLocation(handles_.symProg, "a_pos");
        handles_.symCornerLoc = glGetAttribLocation(handles_.symProg, "a_corner");
        handles_.symTypeLoc   = glGetUniformLocation(handles_.symProg, "u_type");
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

    // (4) Label VAO + VBO. Same layout as AerodromeRenderer's
    //     label path: 6 verts * 4 floats = 96 B per character.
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

// Map a Navaid's type code to the u_type uniform value passed to the
// compass-rose shader. 0 = VOR / VOR-DME / DME (hexagon centre), 1
// = NDB / TACAN (filled-dot centre). The two cases look the same on
// the centre but the user's mental model matches the VFR convention
// (VORs use a hexagon, NDBs use a dot).
namespace {
int navaidTypeUniform(const char* type) noexcept {
    // Type is NUL-terminated. Use the first 3 chars to distinguish
    // "NDB" from "VOR*" / "TACAN" / "DME".
    if (type[0] == 'N' && type[1] == 'D' && type[2] == 'B') return 1;
    return 0;
}
} // namespace

void NavaidRenderer::drawRose(const Camera& camera,
                              const std::vector<std::uint32_t>& ids,
                              bool debug) noexcept {
    if (handles_.symProg == 0u || ids.empty()) return;
    if (handles_.symVao == 0u || handles_.symVbo == 0u) return;
    if (handles_.symPosLoc < 0 || handles_.symCornerLoc < 0) return;

    const float vpW = static_cast<float>(camera.width  > 0u ? camera.width  : 1u);
    const float vpH = static_cast<float>(camera.height > 0u ? camera.height : 1u);
    const float halfClipW = kRosePx * 0.5f / (vpW * 0.5f);
    const float halfClipH = kRosePx * 0.5f / (vpH * 0.5f);

    if (debug) {
        __android_log_print(ANDROID_LOG_INFO, "NavaidRenderer",
            "drawRose: n=%zu vpW=%.0f vpH=%.0f halfClipW=%.4f halfClipH=%.4f",
            ids.size(), vpW, vpH, halfClipW, halfClipH);
    }

    glUseProgram(handles_.symProg);
    const GLint blueLoc  = glGetUniformLocation(handles_.symProg, "u_blue");
    const GLint blackLoc = glGetUniformLocation(handles_.symProg, "u_black");
    const GLint whiteLoc = glGetUniformLocation(handles_.symProg, "u_white");
    const GLint typeLoc  = handles_.symTypeLoc;
    if (blueLoc  >= 0) glUniform4f(blueLoc,  0.24f, 0.45f, 0.85f, 1.0f);
    if (blackLoc >= 0) glUniform4f(blackLoc, 0.00f, 0.00f, 0.00f, 1.0f);
    if (whiteLoc >= 0) glUniform4f(whiteLoc, 1.00f, 1.00f, 1.00f, 1.0f);

    glBindVertexArray(handles_.symVao);
    glBindBuffer(GL_ARRAY_BUFFER, handles_.symVbo);

    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto& rec = store_->record(ids[i]);
        double cx = 0.0, cy = 0.0;
        camera.worldToClip(rec.latDD, rec.lonDD, cx, cy);
        const float fcx = static_cast<float>(cx);
        const float fcy = static_cast<float>(cy);

        // Set the per-record type uniform (0 = VOR/DME hex,
        // 1 = NDB disc). Cheap to re-set; the location is
        // cached on handles_.
        if (typeLoc >= 0) {
            glUniform1i(typeLoc, navaidTypeUniform(rec.type));
        }

        const float lx = fcx - halfClipW;
        const float rx = fcx + halfClipW;
        const float ly = fcy - halfClipH;
        const float ry = fcy + halfClipH;
        // Rotate the quad corners around (fcx, fcy) by
        // headingOffsetRad so the entire rose — including
        // the North needle — rotates with the map in HDG
        // (Track-Up) mode. The local corner attributes stay
        // in [-1, +1]^2; only the clip-space positions are
        // rotated. This means the arrow (which is at local
        // v.y > 0) rotates with the quad and always points
        // to world-north on screen regardless of the
        // camera heading.
        float cosH = 1.0f, sinH = 0.0f;
        if (camera.headingOffsetRad != 0.0) {
            cosH = static_cast<float>(std::cos(camera.headingOffsetRad));
            sinH = static_cast<float>(std::sin(camera.headingOffsetRad));
        }
        auto rot = [&](float px, float py) -> std::pair<float, float> {
            const float dx = px - fcx;
            const float dy = py - fcy;
            return { fcx + cosH * dx - sinH * dy,
                     fcy + sinH * dx + cosH * dy };
        };
        const auto [blx, bly] = rot(lx, ly);
        const auto [brx, bry] = rot(rx, ly);
        const auto [tlx, tly] = rot(lx, ry);
        const auto [trx, try_] = rot(rx, ry);
        // Corner attrs in [-1, +1]^2 so the fragment shader's
        // length(v_corner) reaches 1.0 at the quad edge midpoints
        // (and sqrt(2) at the corners). This is the convention the
        // procedural compass-rose math is calibrated for.
        const float verts[6 * 4] = {
            blx, bly, -1.0f, -1.0f,
            brx, bry,  1.0f, -1.0f,
            tlx, tly, -1.0f,  1.0f,
            tlx, tly, -1.0f,  1.0f,
            brx, bry,  1.0f, -1.0f,
            trx, try_,  1.0f,  1.0f,
        };
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
        glDrawArrays(GL_TRIANGLES, 0, kQuadVerts);
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void NavaidRenderer::drawLabels(const Camera& camera,
                                const std::vector<std::uint32_t>& ids,
                                bool debug) noexcept {
    if (handles_.labelProg == 0u || ids.empty()) return;
    if (handles_.labelVao == 0u || handles_.labelVbo == 0u) return;
    if (handles_.labelPosLoc < 0 || handles_.labelLocalLoc < 0) return;
    if (handles_.labelSampLoc < 0 || handles_.labelUvOffLoc < 0) return;
    if (sdfAtlas_ == nullptr || !sdfAtlas_->ensureGlUploaded()) return;

    // Enable alpha blending so the SDF outline ring's per-pixel alpha
    // (ringMask) antialiases correctly. Same contract as the
    // aerodrome label path.
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float vpW = static_cast<float>(camera.width  > 0u ? camera.width  : 1u);
    const float vpH = static_cast<float>(camera.height > 0u ? camera.height : 1u);
    const float pxToClipX = 2.0f / vpW;
    const float pxToClipY = 2.0f / vpH;
    const float halfClipW = kLabelCharPx * 0.5f * pxToClipX;
    const float halfClipH = kLabelCellPx * 0.5f * pxToClipY;
    const float charStepClipX = (kLabelCharPx + kLabelCharSpacingPx) * pxToClipX;

    glUseProgram(handles_.labelProg);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sdfAtlas_->textureId());
    glUniform1i(handles_.labelSampLoc, 0);

    if (debug) {
        __android_log_print(ANDROID_LOG_INFO, "NavaidRenderer",
            "drawLabels: n=%zu atlas=%u", ids.size(), sdfAtlas_->textureId());
    }

    glBindVertexArray(handles_.labelVao);
    glBindBuffer(GL_ARRAY_BUFFER, handles_.labelVbo);

    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto& rec = store_->record(ids[i]);
        double cx = 0.0, cy = 0.0;
        camera.worldToClip(rec.latDD, rec.lonDD, cx, cy);
        const float fcx = static_cast<float>(cx);
        const float fcy = static_cast<float>(cy);
        // baselineY is the cell centre. The rose top is at
        // fcy + 80*pxToClipY (= kRosePx/2). With kLabelOffsetPxY = 104
        // the entire label clears the rose (24 px clearance).
        const float baselineY = fcy + kLabelOffsetPxY * pxToClipY;

        // Label text: the navaid Ident (e.g. "JSV", "ER"). 4
        // chars max — the NavaidTypes field is ident[8] but real
        // OFMX idents are 2-4 chars.
        const char* ident = rec.ident;
        std::size_t identLen = 0;
        while (identLen < sizeof(rec.ident) && ident[identLen] != '\0') {
            ++identLen;
        }
        if (identLen == 0) continue;
        // Truncate to 4 chars to keep the label compact.
        if (identLen > 4) identLen = 4;

        if (debug && i == 0) {
            __android_log_print(ANDROID_LOG_INFO, "NavaidRenderer",
                "  label[%zu]: ident='%s' clip=(%.3f,%.3f) baselineY=%.3f",
                i, rec.ident, fcx, fcy, baselineY);
        }

        for (std::size_t c = 0; c < identLen; ++c) {
            float uOff = 0.0f, vOff = 0.0f;
            sdfAtlas_->uvOffsetForChar(ident[c], uOff, vOff);
            glUniform2f(handles_.labelUvOffLoc, uOff, vOff);

            const float charCenterX = fcx +
                (static_cast<float>(c) -
                 (static_cast<float>(identLen) - 1.0f) * 0.5f) *
                charStepClipX;

            const float lx = charCenterX - halfClipW;
            const float rx = charCenterX + halfClipW;
            const float ly = baselineY - halfClipH;
            const float ry = baselineY + halfClipH;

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
