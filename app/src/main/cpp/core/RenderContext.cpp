// RenderContext.cpp — EGL setup + swap (M5 / Step 7)
//
// Satisfies: project_plan_scope.md §3 (Unified OpenGL ES Renderer)

#include "core/RenderContext.hpp"

#include <android/native_window.h>
#include <EGL/egl.h>

#include <cstdint>
#include <cstring>

namespace aviation::core {

RenderContext::RenderContext() noexcept = default;

RenderContext::~RenderContext() noexcept {
    shutdown();
}

bool RenderContext::init(std::uint32_t width, std::uint32_t height,
                         ANativeWindow* nativeWindow) noexcept {
    if (isValid()) return true; // idempotent

    width_  = width;
    height_ = height;

    display_ = reinterpret_cast<std::uintptr_t>(eglGetDisplay(
        EGL_DEFAULT_DISPLAY));
    if (display_ == 0) return false;
    EGLDisplay dpy = reinterpret_cast<EGLDisplay>(display_);

    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) return false;

    const EGLint configAttribs[] = {
        EGL_SURFACE_TYPE,
        (nativeWindow != nullptr) ? EGL_WINDOW_BIT : EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16,
        EGL_NONE
    };
    EGLConfig cfg = nullptr;
    EGLint numConfigs = 0;
    if (!eglChooseConfig(dpy, configAttribs, &cfg, 1, &numConfigs) ||
        numConfigs < 1) {
        return false;
    }
    config_ = reinterpret_cast<std::uintptr_t>(cfg);

    if (nativeWindow != nullptr) {
        surface_ = reinterpret_cast<std::uintptr_t>(
            eglCreateWindowSurface(dpy, cfg, nativeWindow, nullptr));
    } else {
        const EGLint pbufferAttribs[] = {
            EGL_WIDTH,  static_cast<EGLint>(width),
            EGL_HEIGHT, static_cast<EGLint>(height),
            EGL_NONE
        };
        surface_ = reinterpret_cast<std::uintptr_t>(
            eglCreatePbufferSurface(dpy, cfg, pbufferAttribs));
    }
    if (surface_ == 0) return false;

    const EGLint contextAttribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE
    };
    context_ = reinterpret_cast<std::uintptr_t>(
        eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, contextAttribs));
    if (context_ == 0) return false;

    if (!eglMakeCurrent(dpy,
                        reinterpret_cast<EGLSurface>(surface_),
                        reinterpret_cast<EGLSurface>(surface_),
                        reinterpret_cast<EGLContext>(context_))) {
        return false;
    }
    return true;
}

bool RenderContext::makeCurrent() noexcept {
    if (!isValid()) return false;
    return eglMakeCurrent(
        reinterpret_cast<EGLDisplay>(display_),
        reinterpret_cast<EGLSurface>(surface_),
        reinterpret_cast<EGLSurface>(surface_),
        reinterpret_cast<EGLContext>(context_)) == EGL_TRUE;
}

bool RenderContext::swap() noexcept {
    if (!isValid()) return false;
    return eglSwapBuffers(
        reinterpret_cast<EGLDisplay>(display_),
        reinterpret_cast<EGLSurface>(surface_)) == EGL_TRUE;
}

void RenderContext::shutdown() noexcept {
    if (display_ == 0) return;
    EGLDisplay dpy = reinterpret_cast<EGLDisplay>(display_);
    if (context_ != 0) {
        eglDestroyContext(dpy, reinterpret_cast<EGLContext>(context_));
        context_ = 0;
    }
    if (surface_ != 0) {
        eglDestroySurface(dpy, reinterpret_cast<EGLSurface>(surface_));
        surface_ = 0;
    }
    eglTerminate(dpy);
    display_ = 0;
    config_  = 0;
}

} // namespace aviation::core
