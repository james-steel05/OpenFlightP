// Engine.cpp — Aviation Navigation Engine core façade implementation (M5)
//
// Satisfies: project_plan_scope.md §3 (Core Architecture Topology)
//            requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Requirements Traceability)

#include "core/Engine.hpp"

#include "core/RenderContext.hpp"
#include "core/Renderer.hpp"
#include "core/VertexBuffer.hpp"

#include <cstdio>
#include <string>

namespace aviation::core {

// PIMPL: holds the GL-side objects so the header doesn't need EGL/GL.
struct Engine::GlState {
    RenderContext  context;
    VertexBuffer   vertices;
    Renderer       renderer;
    std::uint32_t  width  = 0;
    std::uint32_t  height = 0;
};

std::string Engine::handshakeString() noexcept {
    std::string out;
    out.reserve(128);
    out.append("AviationNavigationEngine/");
    out.append(kEngineVersion);
    out.append(" M5-Handshake OK");
    return out;
}

Engine::Engine() noexcept = default;

Engine::~Engine() noexcept {
    shutdownGl();
    delete glState_;
    glState_ = nullptr;
}

bool Engine::isGlReady() const noexcept {
    return glState_ != nullptr && glState_->context.isValid();
}

bool Engine::initGl(std::uint32_t width, std::uint32_t height,
                    ANativeWindow* nativeWindow) noexcept {
    if (glState_ == nullptr) {
        glState_ = new (std::nothrow) GlState();
        if (glState_ == nullptr) return false;
    }
    glState_->width  = width;
    glState_->height = height;
    if (!glState_->context.init(width, height, nativeWindow)) {
        return false;
    }
    glState_->renderer.attach(&glState_->context, &glState_->vertices);
    stats_ = FrameStats{};
    return true;
}

void Engine::shutdownGl() noexcept {
    if (glState_ == nullptr) return;
    glState_->renderer.attach(nullptr, nullptr);
    glState_->context.shutdown();
}

bool Engine::tick(double dtMs) noexcept {
    if (!isGlReady()) return false;
    stats_.frames   += 1;
    stats_.totalMs  += dtMs;
    stats_.lastDtMs  = dtMs;
    if (stats_.frames >= kMaxFrames) {
        // Wrap rather than overflow — preserves the property "frames is
        // monotonic modulo kMaxFrames".
        stats_.frames   = 0;
        stats_.totalMs  = 0.0;
    }
    return true;
}

bool Engine::drawTestTriangle() noexcept {
    if (!isGlReady()) return false;
    // Clip-space triangle (covers the middle of the viewport).
    const float verts[6] = {
        -0.5f, -0.5f,
         0.5f, -0.5f,
         0.0f,  0.5f
    };
    const float rgba[4] = { 0.10f, 0.45f, 0.85f, 1.0f };
    if (!glState_->renderer.drawFrame(verts, 3, rgba)) {
        return false;
    }
    stats_.lastMs = 1.0; // wall-clock capture deferred to M5+ telemetry
    return true;
}

} // namespace aviation::core