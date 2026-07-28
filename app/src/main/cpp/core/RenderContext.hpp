// RenderContext.hpp — EGL pbuffer/ANativeWindow surface wrapper (M5 / Step 7)
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)
//            requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Owns the EGLDisplay / EGLContext / EGLSurface triple. When `nativeWindow`
// is null in `init()`, a pbuffer surface is created (useful for headless
// smoke / device-less CI). When non-null, an ANativeWindow-backed
// EGLSurface is created.
//
// All operations are noexcept. No heap allocations happen during the
// steady state (init allocates once, shutdown frees once).

#pragma once

#include <cstdint>

// ANativeWindow is an Android NDK type. Forward-declare so the header
// compiles without pulling in <android/native_window.h> in host builds.
struct ANativeWindow;

namespace aviation::core {

class RenderContext {
public:
    RenderContext() noexcept;
    ~RenderContext() noexcept;

    RenderContext(const RenderContext&)            = delete;
    RenderContext& operator=(const RenderContext&) = delete;

    // Initialise EGL. If `nativeWindow` is nullptr, a pbuffer of the
    // given size is created. If non-null, an ANativeWindow-backed
    // EGLSurface is created.
    //
    // Returns true on success. On failure, the context is left
    // un-initialised (isValid() returns false).
    bool init(std::uint32_t width, std::uint32_t height,
              ANativeWindow* nativeWindow) noexcept;

    // Make this context current on the calling thread. Returns true
    // on success. Must be called before any GL call.
    bool makeCurrent() noexcept;

    // Swap front/back buffers. Returns true on success.
    bool swap() noexcept;

    // Tear down EGL surfaces and context. Safe to call when un-init.
    void shutdown() noexcept;

    bool   isValid() const noexcept   { return display_ != 0; }
    std::uint32_t width()  const noexcept { return width_;  }
    std::uint32_t height() const noexcept { return height_; }

private:
    // EGL handles are opaque pointers cast through std::uintptr_t so the
    // header compiles without <EGL/egl.h>. The .cpp casts them back.
    std::uintptr_t display_    = 0;
    std::uintptr_t config_     = 0;
    std::uintptr_t context_    = 0;
    std::uintptr_t surface_    = 0;

    std::uint32_t  width_      = 0;
    std::uint32_t  height_     = 0;

    // True when the EGL context + surface were borrowed from
    // GLSurfaceView's internal EGL setup (via eglGetCurrentContext /
    // eglGetCurrentSurface). In this case, shutdown() must NOT destroy
    // them — they are owned by GLSurfaceView.
    bool           borrowed_  = false;
};

} // namespace aviation::core
