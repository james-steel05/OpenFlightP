// TerrainRenderer.cpp — implementation (Step 11).
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Bounded Execution Loops)

#include "terrain/TerrainRenderer.hpp"

#include <cstddef>
#include <cstdio>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#endif

namespace aviation::terrain {

namespace {
#if !defined(AVIATION_HOST_BUILD)
// Vertex shader: pass position + per-vertex elevation + tileId through
// to the fragment shader. Fragment does hillshade (from dFdx/dFdy of
// elevation) and the 6-stop colormap lookup.
constexpr const char* kVertexSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 a_pos;\n"
    "in float a_elev;\n"
    "in float a_tileId;\n"
    "out float v_elev;\n"
    "out float v_tileId;\n"
    "void main() {\n"
    "    v_elev = a_elev;\n"
    "    v_tileId = a_tileId;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

// Fragment shader: Lambertian hillshade (sun at azimuth 315°,
// elevation 45°) multiplied by the 6-stop colormap from
// terrain/TerrainColormap.hpp. The colormap constants MUST match
// kColormapStops byte-for-byte — any drift breaks the visual contract.
// Boundaries are inclusive at both edges — must match colormapLookup()
// in terrain/TerrainColormap.hpp exactly.
constexpr const char* kFragmentSrc =
    "#version 300 es\n"
    "precision highp float;\n"
    "in float v_elev;\n"
    "in float v_tileId;\n"
    "uniform vec3 u_sunDir;\n"
    "out vec4 fragColor;\n"
    "\n"
    "vec3 colormap(float e) {\n"
    "    if (e <= 0.0)      return vec3(0.20, 0.40, 0.55); // water\n"
    "    if (e <= 500.0)    return vec3(0.45, 0.65, 0.35); // lowland\n"
    "    if (e <= 1000.0)   return vec3(0.70, 0.65, 0.45); // highland\n"
    "    if (e <= 1500.0)   return vec3(0.60, 0.50, 0.40); // mountain\n"
    "    if (e <= 2000.0)   return vec3(0.80, 0.80, 0.80); // high mtn\n"
    "    return vec3(1.00, 1.00, 1.00);                     // snow\n"
    "}\n"
    "\n"
    "void main() {\n"
    "    float dhdx = dFdx(v_elev);\n"
    "    float dhdy = dFdy(v_elev);\n"
    "    vec3 n = normalize(vec3(-dhdx, -dhdy, 1.0));\n"
    "    float ndotl = max(dot(n, u_sunDir), 0.0);\n"
    "    float shade = mix(0.35, 1.0, ndotl);\n"
    "    vec3 color = colormap(v_elev);\n"
    "    fragColor = vec4(color * shade, 1.0);\n"
    "}\n";

// Sun direction: azimuth 315° (NW), elevation 45° (high).
// cos(45°)*cos(315°) = 0.707 * 0.707 = 0.500
// cos(45°)*sin(315°) = 0.707 * -0.707 = -0.500
// sin(45°) = 0.707
constexpr float kSunDirX =  0.5f;
constexpr float kSunDirY = -0.5f;
constexpr float kSunDirZ =  0.7071f;
#endif // !AVIATION_HOST_BUILD
} // namespace

TerrainRenderer::TerrainRenderer() noexcept = default;

TerrainRenderer::~TerrainRenderer() noexcept {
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

void TerrainRenderer::attach(ElevationProvider* prov) noexcept {
    prov_ = prov;
}

std::uint32_t TerrainRenderer::loadedTileCount() const noexcept {
    return lastLoadedTileCount_;
}

bool TerrainRenderer::drawFrame(const geo::Camera& cam) noexcept {
    lastFrameOK_ = false;
    if (prov_ == nullptr) return false;

    mesh_.reset();
    mesh_.build(cam, *prov_);
    lastLoadedTileCount_ = static_cast<std::uint32_t>(prov_->size());
    if (mesh_.vertexCount() == 0) return false;

#if defined(AVIATION_HOST_BUILD)
    // No GL on host — mesh build ran, lastFrameOK_ would otherwise be set.
    // Leave lastFrameOK_ false so host tests can distinguish empty vs full.
    return false;
#else
    if (!ensureGlBuffers()) return false;

    glUseProgram(progId_);
    glUniform3f(glGetUniformLocation(progId_, "u_sunDir"),
                kSunDirX, kSunDirY, kSunDirZ);

    glBindVertexArray(vaoId_);
    glBindBuffer(GL_ARRAY_BUFFER, vboId_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(
                     mesh_.vertexCount() * sizeof(TerrainMesh::Vertex)),
                 mesh_.vertices(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboId_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(
                     mesh_.indexCount() * sizeof(std::uint32_t)),
                 mesh_.indices(), GL_DYNAMIC_DRAW);

    glDrawElements(GL_TRIANGLES,
                   static_cast<GLsizei>(mesh_.indexCount()),
                   GL_UNSIGNED_INT, nullptr);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    lastFrameOK_ = true;
    return true;
#endif
}

#if !defined(AVIATION_HOST_BUILD)
bool TerrainRenderer::ensureGlBuffers() noexcept {
    if (vaoId_ != 0u && vboId_ != 0u && eboId_ != 0u && progId_ != 0u) {
        return true;
    }

    if (progId_ == 0u) {
        const GLuint vs = glCreateShader(GL_VERTEX_SHADER);
        if (vs == 0u) return false;
        glShaderSource(vs, 1, &kVertexSrc, nullptr);
        glCompileShader(vs);
        GLint vsStatus = 0;
        glGetShaderiv(vs, GL_COMPILE_STATUS, &vsStatus);
        if (vsStatus == 0) {
            glDeleteShader(vs);
            return false;
        }

        const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
        if (fs == 0u) { glDeleteShader(vs); return false; }
        glShaderSource(fs, 1, &kFragmentSrc, nullptr);
        glCompileShader(fs);
        GLint fsStatus = 0;
        glGetShaderiv(fs, GL_COMPILE_STATUS, &fsStatus);
        if (fsStatus == 0) {
            glDeleteShader(vs); glDeleteShader(fs);
            return false;
        }

        progId_ = glCreateProgram();
        if (progId_ == 0u) {
            glDeleteShader(vs); glDeleteShader(fs);
            return false;
        }
        glAttachShader(progId_, vs);
        glAttachShader(progId_, fs);
        glLinkProgram(progId_);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linkStatus = 0;
        glGetProgramiv(progId_, GL_LINK_STATUS, &linkStatus);
        if (linkStatus == 0) {
            glDeleteProgram(progId_);
            progId_ = 0u;
            return false;
        }

        posAttrLoc_    = glGetAttribLocation(progId_, "a_pos");
        elevAttrLoc_   = glGetAttribLocation(progId_, "a_elev");
        tileIdAttrLoc_ = glGetAttribLocation(progId_, "a_tileId");
    }

    if (vaoId_ == 0u) glGenVertexArrays(1, &vaoId_);
    if (vboId_ == 0u) glGenBuffers(1, &vboId_);
    if (eboId_ == 0u) glGenBuffers(1, &eboId_);
    if (vaoId_ == 0u || vboId_ == 0u || eboId_ == 0u) return false;

    glBindVertexArray(vaoId_);
    glBindBuffer(GL_ARRAY_BUFFER, vboId_);
    // Vertex layout: pos (2 floats) + elev (1 float) + _pad (1 float) +
    // tileId (1 uint32 = 4 bytes) = 20 bytes per vertex.
    constexpr GLsizeiptr kVertexStride = sizeof(TerrainMesh::Vertex);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eboId_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(TerrainMesh::kMaxIndices *
                                         sizeof(std::uint32_t)),
                 nullptr, GL_DYNAMIC_DRAW);

    // a_pos: vec2 at offset 0
    if (posAttrLoc_ >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(posAttrLoc_));
        glVertexAttribPointer(static_cast<GLuint>(posAttrLoc_), 2,
                              GL_FLOAT, GL_FALSE,
                              static_cast<GLsizei>(kVertexStride),
                              reinterpret_cast<void*>(0));
    }
    // a_elev: float at offset 8
    if (elevAttrLoc_ >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(elevAttrLoc_));
        glVertexAttribPointer(static_cast<GLuint>(elevAttrLoc_), 1,
                              GL_FLOAT, GL_FALSE,
                              static_cast<GLsizei>(kVertexStride),
                              reinterpret_cast<void*>(2 * sizeof(float)));
    }
    // a_tileId: uint32 at offset 16. Use glVertexAttribIPointer for
    // integer attribute (matches `in float a_tileId` in the vertex
    // shader by relying on implicit int→float cast at attribute load).
    // Stride is 20 bytes per vertex (see Vertex layout comment above).
    if (tileIdAttrLoc_ >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(tileIdAttrLoc_));
        glVertexAttribIPointer(static_cast<GLuint>(tileIdAttrLoc_), 1,
                               GL_UNSIGNED_INT,
                               static_cast<GLsizei>(kVertexStride),
                               reinterpret_cast<void*>(4 * sizeof(float)));
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
}
#endif // !AVIATION_HOST_BUILD

} // namespace aviation::terrain