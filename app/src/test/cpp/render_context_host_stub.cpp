// render_context_host_stub.cpp — host-side stub for RenderContext.
//
// RenderContext.cpp pulls in <EGL/egl.h> and <android/native_window.h>
// and is intentionally NDK-only. Engine.cpp on the host still needs the
// RenderContext ctor/dtor/init/shutdown/makeCurrent/swap symbols to
// link, so this file provides a minimal no-op implementation. The
// returned `init` / `makeCurrent` / `swap` values are all false, so
// `Engine::initGl` will short-circuit and report !isGlReady() on host.
//
// This file is HOST-BUILD ONLY. It must not be linked into the Android
// shared object — the NDK build uses the real RenderContext.cpp.

#include "core/RenderContext.hpp"

namespace aviation::core {

RenderContext::RenderContext() noexcept = default;

RenderContext::~RenderContext() noexcept {
    shutdown();
}

bool RenderContext::init(std::uint32_t /*width*/,
                         std::uint32_t /*height*/,
                         ANativeWindow* /*nativeWindow*/) noexcept {
    // No EGL on host. Leave display_ at 0 so isValid() returns false.
    return false;
}

bool RenderContext::makeCurrent() noexcept {
    return false;
}

bool RenderContext::swap() noexcept {
    return false;
}

void RenderContext::shutdown() noexcept {
    // Nothing to tear down on host.
    display_ = 0;
    config_  = 0;
    context_ = 0;
    surface_ = 0;
}

} // namespace aviation::core