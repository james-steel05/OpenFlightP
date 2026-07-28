// TileRenderer.cpp — implementation (Step 8)
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)
//
// Follows the same pattern as core::Renderer (Step 7 Task 4):
//   - ensureGlBuffers() is a PRIVATE member, lazily called from
//     drawFrame() so the renderer can be constructed before EGL/GL is
//     up.
//   - The shader is lazily compiled + linked on the first successful
//     frame; dtor tears it down.
//   - All per-frame allocations are zero — the per-tile index buffer
//     lives on the stack.
//
// Host build (AVIATION_HOST_BUILD defined): the GL body is compiled
// out; drawFrame runs the visible-tile picker and returns false so the
// host test can verify the picker path without a real GL context.

#include "geo/TileRenderer.hpp"

#include <cstdio>
#include <cstring>
#include <cmath>

#include "storage/TileTypes.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#include <android/log.h>
#endif

namespace aviation::geo {

namespace {

// Vertex shader: a_pos is in clip space (-1..+1). The tile quad is
// pre-positioned in mercator world → clip space by the CPU so this
// shader just outputs it directly. a_uv is the tile-local UV [0..1].
#if !defined(AVIATION_HOST_BUILD)
constexpr const char* kVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "in vec2 a_uv;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    v_uv = a_uv;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

constexpr const char* kFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "out vec4 fragColor;\n"
    "uniform sampler2D u_tex;\n"
    "void main() {\n"
    "    fragColor = texture(u_tex, v_uv);\n"
    "}\n";
#endif

} // namespace

TileRenderer::TileRenderer() noexcept = default;

TileRenderer::~TileRenderer() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (progId_ != 0u) {
        glDeleteProgram(progId_);
        progId_ = 0u;
    }
    if (vboId_ != 0u) {
        glDeleteBuffers(1, &vboId_);
        vboId_ = 0u;
    }
    if (eboId_ != 0u) {
        glDeleteBuffers(1, &eboId_);
        eboId_ = 0u;
    }
    if (vaoId_ != 0u) {
        glDeleteVertexArrays(1, &vaoId_);
        vaoId_ = 0u;
    }
#endif
}

void TileRenderer::attach(TileCache* cache) noexcept {
    cache_ = cache;
}

void TileRenderer::detach() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // Zero the cached GL handle integers WITHOUT calling glDelete*.
    // The EGL context that owns these handles is about to die (the
    // framework destroys it after MapGLSurfaceView.onPause returns),
    // so glDelete* would either be a no-op (driver has already
    // released the resources) or worse, log spurious errors. The
    // integers are what ensureGlBuffers() checks for its early-return
    // at TileRenderer.cpp:96; zeroing them forces the next initGl to
    // re-run the full upload path against the new EGL context.
    progId_     = 0u;
    vaoId_      = 0u;
    vboId_      = 0u;
    eboId_      = 0u;
    texUnitLoc_ = -1;
#endif
}

#if !defined(AVIATION_HOST_BUILD)

bool TileRenderer::ensureGlBuffers() noexcept {
    // texUnitLoc_ is cached after link; it can be -1 if the driver
    // optimises the uniform out (unused). We don't include it in the
    // early-return so we always retry the full init on the first frame.
    if (vaoId_ != 0u && vboId_ != 0u && eboId_ != 0u && progId_ != 0u) {
        return true;
    }

    __android_log_print(ANDROID_LOG_INFO, "TileRenderer",
                        "ensureGlBuffers: init start vao=%u vbo=%u ebo=%u prog=%u",
                        vaoId_, vboId_, eboId_, progId_);

    // Compile + link the shader program (lazy, once).
    if (progId_ == 0u) {
        const GLuint vs = glCreateShader(GL_VERTEX_SHADER);
        if (vs == 0u) {
            __android_log_print(ANDROID_LOG_ERROR, "TileRenderer",
                                "ensureGlBuffers: glCreateShader(VS) == 0");
            return false;
        }
        glShaderSource(vs, 1, &kVertexSrc, nullptr);
        glCompileShader(vs);
        GLint vsStatus = 0;
        glGetShaderiv(vs, GL_COMPILE_STATUS, &vsStatus);
        if (vsStatus == 0) {
            char infoLog[256];
            glGetShaderInfoLog(vs, sizeof(infoLog) - 1, nullptr, infoLog);
            __android_log_print(ANDROID_LOG_ERROR, "TileRenderer",
                                "ensureGlBuffers: VS compile failed: %s", infoLog);
            glDeleteShader(vs);
            return false;
        }

        const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
        if (fs == 0u) {
            __android_log_print(ANDROID_LOG_ERROR, "TileRenderer",
                                "ensureGlBuffers: glCreateShader(FS) == 0");
            glDeleteShader(vs);
            return false;
        }
        glShaderSource(fs, 1, &kFragmentSrc, nullptr);
        glCompileShader(fs);
        GLint fsStatus = 0;
        glGetShaderiv(fs, GL_COMPILE_STATUS, &fsStatus);
        if (fsStatus == 0) {
            char infoLog[256];
            glGetShaderInfoLog(fs, sizeof(infoLog) - 1, nullptr, infoLog);
            __android_log_print(ANDROID_LOG_ERROR, "TileRenderer",
                                "ensureGlBuffers: FS compile failed: %s", infoLog);
            glDeleteShader(vs);
            glDeleteShader(fs);
            return false;
        }

        progId_ = glCreateProgram();
        if (progId_ == 0u) {
            __android_log_print(ANDROID_LOG_ERROR, "TileRenderer",
                                "ensureGlBuffers: glCreateProgram() == 0");
            glDeleteShader(vs);
            glDeleteShader(fs);
            return false;
        }
        glAttachShader(progId_, vs);
        glAttachShader(progId_, fs);
        glLinkProgram(progId_);
        // Shaders can be deleted after link — the program retains them.
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linkStatus = 0;
        glGetProgramiv(progId_, GL_LINK_STATUS, &linkStatus);
        if (linkStatus == 0) {
            char infoLog[256];
            glGetProgramInfoLog(progId_, sizeof(infoLog) - 1, nullptr, infoLog);
            __android_log_print(ANDROID_LOG_ERROR, "TileRenderer",
                                "ensureGlBuffers: link failed: %s", infoLog);
            glDeleteProgram(progId_);
            progId_ = 0u;
            return false;
        }
        // Cache the u_tex uniform location. May be -1 if the driver
        // optimises it out (e.g. whole-program optimization, or the
        // uniform being deemed "not used"). We guard at draw time.
        texUnitLoc_ = glGetUniformLocation(progId_, "u_tex");
        __android_log_print(ANDROID_LOG_INFO, "TileRenderer",
                            "ensureGlBuffers: linked prog=%u texUnitLoc_=%d",
                            progId_, texUnitLoc_);
    }

    // Allocate VAO + VBO + EBO. Each buffer is sized for the maximum
    // per-frame upload (16 tiles × 16 floats for VBO, 16 tiles × 6
    // indices for EBO); we re-emit it every frame via glBufferSubData.
    if (vaoId_ == 0u) glGenVertexArrays(1, &vaoId_);
    if (vboId_ == 0u) glGenBuffers(1, &vboId_);
    if (eboId_ == 0u) glGenBuffers(1, &eboId_);
    if (vaoId_ == 0u || vboId_ == 0u || eboId_ == 0u) return false;

    glBindVertexArray(vaoId_);
    glBindBuffer(GL_ARRAY_BUFFER, vboId_);
    // kMaxVisibleTiles (5x5 = 25) * 4 verts * 4 floats (x, y, u, v).
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(aviation::geo::Camera::kMaxVisibleTiles *
                                         4 * 4 * sizeof(float)),
                 nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboId_);
    // kMaxVisibleTiles * 2 triangles * 3 indices.
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(aviation::geo::Camera::kMaxVisibleTiles *
                                         6 * sizeof(GLushort)), nullptr,
                 GL_DYNAMIC_DRAW);

    const GLint posLoc = glGetAttribLocation(progId_, "a_pos");
    if (posLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(posLoc));
        glVertexAttribPointer(static_cast<GLuint>(posLoc), 2, GL_FLOAT,
                              GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(0));
    }
    const GLint uvLoc = glGetAttribLocation(progId_, "a_uv");
    if (uvLoc >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(uvLoc));
        glVertexAttribPointer(static_cast<GLuint>(uvLoc), 2, GL_FLOAT,
                              GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<void*>(2 * sizeof(float)));
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
}

#endif // !AVIATION_HOST_BUILD

bool TileRenderer::drawFrame(const Camera& cam) noexcept {
    // The visible-tile picker runs in BOTH host and device builds —
    // it's pure math. The host path stops here and returns false so the
    // host test can verify the picker without a real GL context.
    std::array<aviation::storage::TileKey, aviation::geo::Camera::kMaxVisibleTiles> keys{};
    std::size_t n = 0;
    cam.visibleTiles(keys, n);
    if (n == 0) return false;

#if defined(AVIATION_HOST_BUILD)
    // No GL on host — visible-tile picker ran, drawFrame returns false.
    (void)cache_;
    return false;
#else
    if (cache_ == nullptr) return false;
    if (!ensureGlBuffers()) return false;

    // Drain the async tile-fetch worker's ready queue BEFORE building
    // the per-tile draw list, so the just-uploaded handles are visible
    // to cache_->textureHandle() in the same frame. This is what makes
    // a non-blocking textureHandle() actually useful — without it the
    // first frame after a pan would skip the freshly-decoded tiles
    // and they'd only appear on the second frame, adding 16 ms of
    // perceived lag to every pan.
    cache_->flushReady();

    // Build per-tile interleaved vertex data (pos[2] + uv[2], 4 verts
    // per tile). World space: each tile occupies [tx, tx+1] × [ty, ty+1]
    // in the mercator tile-grid at integer zoom floor(zoom).
    constexpr std::size_t kVertsPerTile = 4;
    constexpr std::size_t kFloatsPerVert = 4;  // x, y, u, v
    constexpr std::size_t kFloatsPerTile = kVertsPerTile * kFloatsPerVert;
    float tileVerts[aviation::geo::Camera::kMaxVisibleTiles * kFloatsPerTile];

    const int izoom = static_cast<int>(cam.zoom);
    const double scale = static_cast<double>(1ULL << izoom);
    const double tw = 1.0 / scale;

    // Camera-relative projection. The visible 4x4 tile grid is centred
    // on the camera: each tile's world corner minus the camera's world
    // position, scaled so 4 tiles cover clip width 2. This keeps the
    // camera at clip (0, 0) regardless of where the camera lands within
    // its own tile (the picker walks integer tiles so the camera can be
    // 0..1 sub-tile offsets from the bbox center).
    double camWx = 0.0, camWy = 0.0;
    cam.worldCoords(cam.lat, cam.lon, camWx, camWy);
    // 1 world-unit (= 1 full mercator world) -> scale/2 clip units.
    // The visible 5x5 grid is centred on the camera's integer tile; the
    // 5-tile-wide row spans 5 * (1/scale) = 5/scale world units, which
    // is 2.5 clip units — slightly wider than the 2-unit viewport so the
    // camera can sit at any sub-tile position without revealing empty
    // pixels at the edges.
    const double kClipPerWorldUnit = scale / 2.0;

    for (std::size_t i = 0; i < n; ++i) {
        const auto& k = keys[i];
        // Skip tiles with mismatched zoom (shouldn't happen, but be safe).
        if (static_cast<int>(k.z) != izoom) continue;
        // Mercator world corners of this tile in slippy coords.
        const double tx = static_cast<double>(k.x) / scale;
        const double ty = static_cast<double>(
            static_cast<long>(scale) - 1L -
            static_cast<long>(k.y)) / scale;

        // Map tile corners to clip space, centred on the camera.
        // ty is slippy (top-down) so the clip Y is flipped: +clip_y
        // points up. Each corner is its own (x, y) — they must stay
        // independent because the rotation block below mutates them
        // in place. Sharing y between bl/br (or any other pair) would
        // make the second corner use the post-rotation value of the
        // first and produce a malformed quad (half-tile black,
        // seams misaligned between adjacent tiles).
        double blx = static_cast<double>((tx       - camWx) * kClipPerWorldUnit);
        double bly = static_cast<double>(-(ty + tw - camWy) * kClipPerWorldUnit);
        double brx = static_cast<double>((tx + tw  - camWx) * kClipPerWorldUnit);
        double bry = static_cast<double>(-(ty + tw - camWy) * kClipPerWorldUnit);
        double tlx = static_cast<double>((tx       - camWx) * kClipPerWorldUnit);
        double tly = static_cast<double>(-(ty       - camWy) * kClipPerWorldUnit);
        double trx = static_cast<double>((tx + tw  - camWx) * kClipPerWorldUnit);
        double try_ = static_cast<double>(-(ty       - camWy) * kClipPerWorldUnit);

        // Heading-up rotation around the camera origin (which is at
        // clip (0, 0) by construction). The rotation is inlined here
        // rather than calling cam.worldToClip() per corner because the
        // per-corner worldCoords() calls would be wasted work — we
        // already have camWx/camWy and only need the corner deltas.
        // Keep this in sync with the rotation block in
        // Camera::worldToClip so the tiles, airspaces, and obstacles
        // rotate as a single world in heading-up mode.
        if (cam.headingOffsetRad != 0.0) {
            const double c = std::cos(cam.headingOffsetRad);
            const double s = std::sin(cam.headingOffsetRad);
            const auto rot = [&](double& x, double& y) {
                const double rx = c * x - s * y;
                const double ry = s * x + c * y;
                x = rx; y = ry;
            };
            rot(blx, bly);
            rot(brx, bry);
            rot(tlx, tly);
            rot(trx, try_);
        }

        // Four corners: bl, br, tl, tr. UV mapping: with the ES 3.0
        // default (UNPACK_FLIP_Y=false), the first row of the source
        // pixel buffer (PNG row 0, which is the TOP of the image =
        // geographic NORTH) is uploaded to texture (u=0, v=0) in GL
        // coordinate space. So v=0 = top of image (north), v=1 =
        // bottom of image (south). The bl vertex sits on the south
        // edge of the tile, so it must sample v=1 (south of image).
        // The tl vertex sits on the north edge, so it samples v=0
        // (north of image). u is unchanged: bl=tl=u=0 (west),
        // br=tr=u=1 (east).
        tileVerts[i * kFloatsPerTile + 0]  = blx;   // bl x
        tileVerts[i * kFloatsPerTile + 1]  = bly;   // bl y
        tileVerts[i * kFloatsPerTile + 2]  = 0.0f;  // bl u
        tileVerts[i * kFloatsPerTile + 3]  = 1.0f;  // bl v (south = v=1)

        tileVerts[i * kFloatsPerTile + 4]  = brx;   // br x
        tileVerts[i * kFloatsPerTile + 5]  = bry;   // br y
        tileVerts[i * kFloatsPerTile + 6]  = 1.0f;  // br u
        tileVerts[i * kFloatsPerTile + 7]  = 1.0f;  // br v (south)

        tileVerts[i * kFloatsPerTile + 8]  = tlx;   // tl x
        tileVerts[i * kFloatsPerTile + 9]  = tly;   // tl y
        tileVerts[i * kFloatsPerTile + 10] = 0.0f;  // tl u
        tileVerts[i * kFloatsPerTile + 11] = 0.0f;  // tl v (north = v=0)

        tileVerts[i * kFloatsPerTile + 12] = trx;   // tr x
        tileVerts[i * kFloatsPerTile + 13] = try_;  // tr y
        tileVerts[i * kFloatsPerTile + 14] = 1.0f;  // tr u
        tileVerts[i * kFloatsPerTile + 15] = 0.0f;  // tr v (north)
    }

    // Build index buffer: 6 indices per tile, consecutive quads.
    GLushort idxBuf[aviation::geo::Camera::kMaxVisibleTiles * 6];
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t base = i * kVertsPerTile;
        idxBuf[i * 6 + 0] = static_cast<GLushort>(base + 0);
        idxBuf[i * 6 + 1] = static_cast<GLushort>(base + 1);
        idxBuf[i * 6 + 2] = static_cast<GLushort>(base + 2);
        idxBuf[i * 6 + 3] = static_cast<GLushort>(base + 2);
        idxBuf[i * 6 + 4] = static_cast<GLushort>(base + 1);
        idxBuf[i * 6 + 5] = static_cast<GLushort>(base + 3);
    }

    glBindVertexArray(vaoId_);
    glBindBuffer(GL_ARRAY_BUFFER, vboId_);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(n * kFloatsPerTile * sizeof(float)),
                    tileVerts);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboId_);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(n * 6 * sizeof(GLushort)),
                    idxBuf);

    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(progId_);

    // Bind texture unit 0 and tell the shader to use it.
    glActiveTexture(GL_TEXTURE0);
    // Set the u_tex uniform to unit 0.
    if (texUnitLoc_ >= 0) {
        glUniform1i(texUnitLoc_, 0);
    } else {
        __android_log_print(ANDROID_LOG_ERROR, "TileRenderer",
                            "drawFrame: texUnitLoc_=%d — sampler NOT bound!",
                            texUnitLoc_);
    }

    // Draw each visible tile, binding its texture before the draw call.
    for (std::size_t i = 0; i < n; ++i) {
        const auto& k = keys[i];
        const std::uint32_t tex = cache_->textureHandle(k);
        if (tex == 0) {
            continue;
        }
        glBindTexture(GL_TEXTURE_2D, tex);
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT,
                       reinterpret_cast<void*>(i * 6 * sizeof(GLushort)));
    }
    glDisable(GL_BLEND);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
#endif
}

} // namespace aviation::geo