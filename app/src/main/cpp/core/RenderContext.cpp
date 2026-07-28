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

#include <android/log.h>

bool RenderContext::init(std::uint32_t width, std::uint32_t height,
                         ANativeWindow* nativeWindow) noexcept {
    if (isValid()) return true; // idempotent

    width_  = width;
    height_ = height;

    display_ = reinterpret_cast<std::uintptr_t>(eglGetDisplay(
        EGL_DEFAULT_DISPLAY));
    if (display_ == 0) {
        __android_log_print(ANDROID_LOG_ERROR, "AviationEngineJNI",
                            "RenderContext::init: eglGetDisplay==0");
        return false;
    }
    EGLDisplay dpy = reinterpret_cast<EGLDisplay>(display_);

    EGLint major = 0, minor = 0;
    if (!eglInitialize(dpy, &major, &minor)) {
        __android_log_print(ANDROID_LOG_ERROR, "AviationEngineJNI",
                            "RenderContext::init: eglInitialize failed");
        return false;
    }

    const EGLint configAttribs[] = {
        EGL_SURFACE_TYPE,
        EGL_WINDOW_BIT,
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
        __android_log_print(ANDROID_LOG_ERROR, "AviationEngineJNI",
                            "RenderContext::init: eglChooseConfig failed numConfigs=%d",
                            numConfigs);
        return false;
    }
    config_ = reinterpret_cast<std::uintptr_t>(cfg);

    // GLSurfaceView already owns the EGL context and window surface (set up
    // internally before our Renderer.onSurfaceCreated callback fires). Do
    // NOT create a second context + surface on the same window — that fails
    // with "native_window_api_connect failed (already connected to another
    // API?)". Instead, query the already-current context + surface via
    // eglGetCurrentContext / eglGetCurrentSurface and adopt them.
    // NOTE: this only works because we run ON the GL thread (the
    // GLSurfaceView GL thread). If init is called from any other thread,
    // eglGetCurrentContext would be EGL_NO_CONTEXT.
    const EGLContext eglCtx = eglGetCurrentContext();
    const EGLSurface eglSurf = eglGetCurrentSurface(EGL_DRAW);
    __android_log_print(ANDROID_LOG_INFO, "AviationEngineJNI",
                        "RenderContext::init: adopted existing EGL ctx=%p surf=%p",
                        (void*)eglCtx, (void*)eglSurf);
    if (eglCtx == EGL_NO_CONTEXT || eglSurf == EGL_NO_SURFACE) {
        __android_log_print(ANDROID_LOG_ERROR, "AviationEngineJNI",
                            "RenderContext::init: no current EGL context/surface — "
                            "isValid() will be false; tick() will no-op until "
                            "GLSurfaceView re-creates its context");
        // Do NOT mark display_/config_ as valid — we have no usable context.
        eglTerminate(dpy);
        display_ = 0;
        config_ = 0;
        return false;
    }
    display_  = reinterpret_cast<std::uintptr_t>(dpy);
    config_   = reinterpret_cast<std::uintptr_t>(cfg);
    context_  = reinterpret_cast<std::uintptr_t>(eglCtx);
    surface_  = reinterpret_cast<std::uintptr_t>(eglSurf);
    borrowed_ = true;

    // GLSurfaceView's internal EGL context is already current on this
    // thread, so eglMakeCurrent is a no-op (but we call it anyway to
    // be safe and to set our instance as current for potential sub-calls).
    if (!eglMakeCurrent(dpy, eglSurf, eglSurf, eglCtx)) {
        __android_log_print(ANDROID_LOG_ERROR, "AviationEngineJNI",
                            "RenderContext::init: eglMakeCurrent failed");
        shutdown();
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
    if (context_ != 0 && !borrowed_) {
        eglDestroyContext(dpy, reinterpret_cast<EGLContext>(context_));
        context_ = 0;
    }
    if (surface_ != 0 && !borrowed_) {
        eglDestroySurface(dpy, reinterpret_cast<EGLSurface>(surface_));
        surface_ = 0;
    }
    if (!borrowed_) {
        eglTerminate(dpy);
    }
    display_ = 0;
    config_  = 0;
    borrowed_ = false;
}

} // namespace aviation::core
