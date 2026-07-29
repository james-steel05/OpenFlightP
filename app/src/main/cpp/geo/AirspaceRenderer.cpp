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
#include <cmath>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#include <android/log.h>
#endif

namespace aviation::geo {

namespace {
constexpr std::uint8_t kFillAlpha    = 32;   // ~0.125 * 255 — lighter so the underlying map stays visible
constexpr std::uint8_t kOutlineAlpha = 255;

Rgba8 fillFor(char c) noexcept {
    // OpenAir class-code -> RGBA fill colour. Alpha is fixed at
    // kFillAlpha so the underlying tile map shows through. Each row
    // is the user's chosen colour for that class code; the case
    // labels match the bytes that AirspaceStore stores verbatim from
    // the OpenAir input. TMA airspaces carry class code 'T' and get
    // a distinct shade of purple from class 'C'.
    switch (c) {
        case 'A':
            return {229,  57,  53, kFillAlpha };  // red
        case 'B':
            return { 25, 118, 210, kFillAlpha };  // dark blue
        case 'C':
            return {156,  39, 176, kFillAlpha };  // deep purple
        case 'D':
            return {  3, 169, 244, kFillAlpha };  // light blue
        case 'T':
            return {186, 104, 200, kFillAlpha };  // lavender (TMA)
        case 'R':
            return {139,   0,   0, kFillAlpha };  // dark red
        case 'P':
            return {229,  57,  53, kFillAlpha };  // red (same as A)
        case 'Q':
            return {245, 124,   0, kFillAlpha };  // orange
        case 'G':
            return {104, 159,  56, kFillAlpha };  // olive green
        case 'W':
            return {180, 180, 180, kFillAlpha };  // grey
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

void AirspaceRenderer::detach() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    // See TileRenderer::detach() — we zero the cached program handles
    // without calling glDelete* because the EGL context that owns
    // them is about to be torn down. ensureGlBuffers()'s early-return
    // at line 363 checks these integers; zeroing forces re-link.
    fillProg_    = 0u;
    outProg_     = 0u;
    fillColorLoc_ = -1;
    outColorLoc_  = -1;
#endif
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

#if !defined(AVIATION_HOST_BUILD)
    static int diagN = 0;
#endif

    // Attribute locations are cached at link time (see ensureGlBuffers).
    // Per-frame glGetAttribLocation on Mali returns -1 for a freshly
    // linked program that hasn't been bound yet, which silently dropped
    // the fill pass on the first run. The cached values are constant
    // for the program's lifetime.
    const GLint fillPosLoc = fillPosLoc_;
    const GLint outPosLoc  = outPosLoc_;

    // Step 9 review: enable alpha blending so the translucent fill
    // (alpha 32/255) actually shows the underlying tile map through.
    // The TileRenderer enables GL_BLEND for its own pass and disables
    // it on the way out, so the airspace draw inherits blend-off
    // otherwise — silently dropping the fill alpha and rendering every
    // polygon as a solid opaque blob. We enable it here and leave it
    // on for the outline pass (outline is alpha 255, so the
    // premultiplied src*1 + dst*(1-srcA) blend is a no-op for the
    // visible result). Standard straight-alpha (non-premultiplied)
    // blend — matches the TileRenderer's existing settings.
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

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
        // Convert polygon (lat, lon) into camera-relative clip-space
        // (x, y) into vertexBuf_ (bounded by kMaxAirspaceVertices).
        // Mirrors the projection the tile renderer uses, so the
        // airspace polygons track the tile map as the camera pans/zooms.
        const std::size_t polyN = std::min(rec.airspace.polygon.size(),
            static_cast<std::size_t>(
                aviation::parser::kMaxAirspaceVertices));
#if !defined(AVIATION_HOST_BUILD)
        // ponytail: projection-bounds diagnostic — log the first
        // vertex of the first visible polygon per tick so we can
        // confirm whether clip-space values land inside [-1, +1].
        bool loggedFirst = false;
#endif
        for (std::size_t i = 0; i < polyN; ++i) {
            const auto& v = rec.airspace.polygon[i];
            double cx = 0.0, cy = 0.0;
            camera.worldToClip(v.lat, v.lon, cx, cy);
            vertexBuf_[2 * i    ] = static_cast<float>(cx);
            vertexBuf_[2 * i + 1] = static_cast<float>(cy);
#if !defined(AVIATION_HOST_BUILD)
            if (!loggedFirst && diagN < 3) {
                __android_log_print(ANDROID_LOG_INFO, "AirspaceRenderer",
                    "diag proj #%d: id=%u v0=(lat=%.4f,lon=%.4f) -> "
                    "(cx=%.4f, cy=%.4f)",
                    diagN, id, v.lat, v.lon, cx, cy);
                loggedFirst = true;
            }
#endif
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
#if !defined(AVIATION_HOST_BUILD)
        if (diagN < 3) {
            __android_log_print(ANDROID_LOG_INFO, "AirspaceRenderer",
                "diag draw #%d: id=%u idxCount=%u classCode=%c "
                "fillProg=%u outProg=%u fillPosLoc=%d",
                diagN, id,
                static_cast<unsigned>(rec.indices.size()),
                rec.airspace.classCode,
                fillProg_, outProg_, fillPosLoc);
        }
#endif
    }
    if (fillPosLoc >= 0) {
        glDisableVertexAttribArray(static_cast<GLuint>(fillPosLoc));
    }

    // Step 9 review — outline pass. We render a solid border by
    // extruding the polygon in clip space: for each vertex compute the
    // outward miter normal (bisector of the previous and next edges),
    // then emit an outer/inner ring of vertices. The triangle strip
    // alternates outer/inner per polygon vertex to fill the band
    // between the two rings. Width is kOutlineWidthCssPx in CSS
    // pixels, scaled to clip space via the viewport height (clip-y
    // range is [-1, +1] = `camera.height` CSS pixels).
    //
    // Why a rendered ring rather than glLineWidth + GL_LINE_LOOP:
    // GLES 3.0 clamps line width to 1.0 on the vast majority of
    // drivers, so the original `GL_LINE_LOOP` was a 1-pixel hairline
    // — invisible on a 3x-DPI phone. A filled triangle-strip ring
    // scales with zoom (thicker at low zoom, when airspaces cover more
    // screen), looks the same across DPIs, and naturally produces a
    // solid (alpha 255) border.
    //
    // Miter join: the bisector of (ePrev, eNext) is the correct normal
    // direction. The miter offset grows as halfWidth/cos(θ/2) so the
    // outer ring's chord midpoints stay halfWidth from the polygon —
    // without this, coarsely-tessellated arcs (Δ ≳ 45°) render
    // noticeably thinner than straight edges because the chord
    // between two adjacent outer-ring vertices "caves in" between
    // them. We clamp the miter LENGTH (not the scale) at
    // kMiterLimit × halfWidth, where kMiterLimit = 1.2 means "band
    // may grow up to 20% before bevel kicks in". Anything sharper
    // bevels: the band stays attached to both adjacent edges but
    // narrows locally at the corner, which keeps the overall stroke
    // weight visually uniform instead of bulging at every vertex.
    //
    // Math: for unit-length edge normals n_prev, n_next the bisector
    // has magnitude |n_prev+n_next| = 2·cos(θ/2) where θ is the turn
    // angle at the vertex. cos(θ/2) = |bisector|/2, so the miter
    // length = halfWidth/cos(θ/2) = 2·halfWidth/|bisector|.
    //
    // Winding: the OpenAir parser produces CCW polygons in lat/lon
    // (north-up). `camera.worldToClip` flips the y axis, so the
    // projected polygon is CW in clip space. The bisector normal
    // points "outward" in clip space (away from the polygon interior)
    // for a CCW polygon in the projection's own frame; for a CW
    // polygon it would point inward. We don't detect winding here
    // because the ring is opaque — if the normal flipped inward, the
    // border would still form a closed ring around the polygon, just
    // overlapping the fill. Acceptable for v1; add a winding flip if
    // it ever shows up wrong on device.
    constexpr float kOutlineWidthCssPx = 3.0f;
    // Band thickness may grow up to 10% before bevel kicks in.
    // Anything sharper bevels so the stroke stays visually uniform
    // instead of bulging at corners.
    constexpr float kMiterLimit        = 1.1f;
    const float halfWidthClip = (camera.height > 0)
        ? (kOutlineWidthCssPx / static_cast<float>(camera.height))
        : 0.001f;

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
        if (polyN < 2) continue;

        // Project every vertex once into a small local array. We can't
        // use vertexBuf_ directly because we need random access to
        // neighbours (prev/next) and the buffer is laid out as
        // [outer0, inner0, outer1, inner1, ...] for the triangle strip.
        // For typical airspace polygons (< 200 vertices) a stack array
        // is cheap and avoids touching the heap.
        if (polyN > 1024) {
            // Hard cap: skip absurdly large polygons to keep the
            // per-frame budget bounded. The current dataset (316
            // airspaces, max ~80 vertices) never approaches this.
            continue;
        }
        float projX[1024];
        float projY[1024];
        for (std::size_t i = 0; i < polyN; ++i) {
            const auto& v = rec.airspace.polygon[i];
            double cx = 0.0, cy = 0.0;
            camera.worldToClip(v.lat, v.lon, cx, cy);
            projX[i] = static_cast<float>(cx);
            projY[i] = static_cast<float>(cy);
        }

        // Build the two rings. Layout in vertexBuf_:
        //   [outer0_x, outer0_y, inner0_x, inner0_y,
        //    outer1_x, outer1_y, inner1_x, inner1_y, ...]
        // = 4 floats per polygon vertex, 2*polyN ring vertices total.
        for (std::size_t i = 0; i < polyN; ++i) {
            const std::size_t ip = (i + polyN - 1) % polyN; // prev
            const std::size_t in = (i + 1) % polyN;         // next
            // Edge vectors (in clip space).
            const float exPrev = projX[i] - projX[ip];
            const float eyPrev = projY[i] - projY[ip];
            const float exNext = projX[in] - projX[i];
            const float eyNext = projY[in] - projY[i];
            // Outward normal of each edge (perp in 2D: rotate +90°).
            // The polygon's winding determines sign; for the rendered
            // ring we want the bisector to point away from the
            // polygon's interior, which (for our CW clip-space
            // winding) is the negative cross of each edge.
            // n = (-ey, ex) for an edge going from prev->i (CW) gives
            // the outward normal when the polygon is wound CW.
            const float nxPrev = -eyPrev;
            const float nyPrev =  exPrev;
            const float nxNext = -eyNext;
            const float nyNext =  exNext;
            // Bisector.
            float bx = nxPrev + nxNext;
            float by = nyPrev + nyNext;
            const float blen = std::sqrt(bx * bx + by * by);
            // Unit bisector direction. miterLen is the offset
            // distance along that direction so the band's chord
            // midpoints stay halfWidth from the polygon — without
            // the /blen term, arcs render thinner than straight
            // edges (the chord between two adjacent outer-ring
            // vertices "caves in" between them). Clamp at
            // kMiterLimit×halfWidth; above that we flat-cap to a
            // bevel (band stays attached to both edges, narrows at
            // the corner).
            const float invB = (blen > 1e-6f) ? (1.0f / blen) : 0.0f;
            const float maxMiter = kMiterLimit * halfWidthClip;
            const float miterLen = (blen > 1e-6f)
                ? std::min((2.0f * halfWidthClip) * invB, maxMiter)
                : maxMiter;
            const float offX = bx * invB * miterLen;
            const float offY = by * invB * miterLen;
            // Outer = proj + offset, inner = proj - offset.
            const std::size_t base = 4 * i;
            vertexBuf_[base    ] = projX[i] + offX;
            vertexBuf_[base + 1] = projY[i] + offY;
            vertexBuf_[base + 2] = projX[i] - offX;
            vertexBuf_[base + 3] = projY[i] - offY;
        }

        glVertexAttribPointer(static_cast<GLuint>(outPosLoc), 2,
                              GL_FLOAT, GL_FALSE, 0,
                              vertexBuf_.data());
        glEnableVertexAttribArray(static_cast<GLuint>(outPosLoc));
        // Triangle strip across the outer/inner rings. GL interprets
        // the strip as: (outer0, inner0, outer1, inner1, outer2, ...).
        // 2*polyN vertices. The fragment shader is the same
        // uniform-color one used by the fill, so the band between the
        // two rings is filled with `out` (alpha 255 = solid).
        glDrawArrays(GL_TRIANGLE_STRIP, 0,
                     static_cast<GLsizei>(2 * polyN));
#if !defined(AVIATION_HOST_BUILD)
        if (diagN < 3) {
            __android_log_print(ANDROID_LOG_INFO, "AirspaceRenderer",
                "diag draw #%d: outline id=%u polyN=%u",
                diagN, id, static_cast<unsigned>(polyN));
        }
#endif
    }
    if (outPosLoc >= 0) {
        glDisableVertexAttribArray(static_cast<GLuint>(outPosLoc));
    }
    // Match TileRenderer's contract: leave blend off on the way out so
    // the next subsystem (ObstacleRenderer) starts from a known state.
    // Each renderer that needs alpha should re-enable it explicitly.
    glDisable(GL_BLEND);
#if !defined(AVIATION_HOST_BUILD)
    if (diagN < 3) {
        __android_log_print(ANDROID_LOG_INFO, "AirspaceRenderer",
            "diag done: visible=%u fillProg=%u outProg=%u",
            lastVisibleCount_, fillProg_, outProg_);
        ++diagN;
    }
#endif
    return true;
#endif
}

#if !defined(AVIATION_HOST_BUILD)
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
        // Attribute location too — same lifecycle, but querying at
        // first drawFrame is unreliable on Mali when the program has
        // not had a chance to be bound yet. Cache immediately.
        fillPosLoc_  = glGetAttribLocation(fillProg_, "a_pos");
    }
    if (outProg_ == 0u) {
        if (!compileProgram(kOutVertexSrc, kOutFragmentSrc, outProg_)) {
            return false;
        }
        outColorLoc_ = glGetUniformLocation(outProg_, "u_color");
        outPosLoc_  = glGetAttribLocation(outProg_, "a_pos");
    }
    return true;
}
#endif

} // namespace aviation::geo