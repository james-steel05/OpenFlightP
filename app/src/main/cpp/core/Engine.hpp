// Engine.hpp — Aviation Navigation Engine core façade (M5 / Step 7)
//
// Satisfies: project_plan_scope.md §3 (Core Architecture Topology)
//            requirements_spec.md §3.1 (Pre-allocation Strategy)
//            requirements_spec.md §3.2 (Requirements Traceability)
//
// M5 wires the EGL/GL ES render loop into the existing engine. The
// `initGl` / `shutdownGl` / `tick` / `drawTestTriangle` / `frameStats`
// surface is what the JNI layer drives per-frame. Every buffer is
// pre-allocated at init — `tick` and `drawFrame` never allocate.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

struct ANativeWindow;

namespace aviation::core {

// Semantic version of the C++ navigation engine. Bumped per milestone;
// embedded in the JNI handshake string so Android-side code can log it
// for verification of compilation integrity. M5 → "0.5.0-M5".
inline constexpr const char* kEngineVersion = "0.5.0-M5";

// Hard upper bound on subsystem count enforced at startup. Keeps the
// engine array pre-allocated and deterministic per requirements_spec.md
// §3.1 (Pre-allocation Strategy).
inline constexpr std::size_t kMaxSubsystems = 16;

// Hard upper bound on the number of frames the tick loop counts to
// before wrapping. Used by the deterministic host test (DO-178C §3.2).
inline constexpr std::uint64_t kMaxFrames = 1ULL << 32; // ~4.3e9

// Frame telemetry struct (POD aggregate, no heap).
struct FrameStats {
    std::uint64_t frames     = 0;   // total ticks since initGl
    double        totalMs    = 0.0; // sum of dtMs
    double        lastMs     = 0.0; // wall-clock ms of last drawFrame
    double        lastDtMs   = 0.0; // dt of last tick
    std::uint64_t allocCount = 0;   // number of heap allocs since initGl
};

class Engine {
public:
    Engine() noexcept;
    ~Engine() noexcept;

    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;

    // Returns the engine version string. Used by the JNI handshake in
    // native-lib.cpp to confirm JNI ↔ native linkage.
    static const char* version() noexcept { return kEngineVersion; }

    // Composes the human-readable environment handshake string surfaced
    // by JNI to the Android layer. Format is stable so the Kotlin side
    // can pattern-match on it during M1+ verification.
    static std::string handshakeString() noexcept;

    // Initialise EGL + GL. Returns false on EGL/GL failure (the
    // function logs via __android_log_print on Android; on host the
    // call returns false with no side effects so the test stays green).
    bool initGl(std::uint32_t width, std::uint32_t height,
                ANativeWindow* nativeWindow) noexcept;

    // Tear down EGL. Safe to call when not initialised.
    void shutdownGl() noexcept;

    // Advance the deterministic tick by `dtMs`. Updates `frameStats()`.
    // Returns false if initGl has not been called.
    bool tick(double dtMs) noexcept;

    // Upload a 3-vertex clip-space triangle and draw one frame.
    // Returns true if eglSwapBuffers succeeded.
    bool drawTestTriangle() noexcept;

    // Current frame telemetry. Read-only after `tick`.
    const FrameStats& frameStats() const noexcept { return stats_; }

    // True iff initGl succeeded.
    bool isGlReady() const noexcept;

private:
    std::uint8_t  subsystemSlots_[kMaxSubsystems] = {};
    std::size_t   activeSubsystems_                = 0;
    FrameStats    stats_                           = {};

    // PIMPL-style forward declarations keep the GL includes out of this
    // header. The .cpp owns the actual RenderContext/Renderer/VertexBuffer.
    struct GlState;
    GlState*      glState_ = nullptr;
};

} // namespace aviation::core