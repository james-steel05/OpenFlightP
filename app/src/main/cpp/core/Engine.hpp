// Engine.hpp — Aviation Navigation Engine core façade (M1 / Step 1 skeleton)
//
// Satisfies: project_plan_scope.md §3 (Core Architecture Topology)
//            requirements_spec.md §3.2 (Requirements Traceability — file tag)
//
// This header declares the engine façade that the JNI layer talks to. The
// concrete lifecycle (init, frame tick, shutdown) is wired up in later
// milestones — M1 only verifies the C++ toolchain produces a loadable
// shared object and that the JNI handshake round-trips a version string.

#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

namespace aviation::core {

// Semantic version of the C++ navigation engine. Bumped per milestone;
// embedded in the JNI handshake string so Android-side code can log it
// for verification of compilation integrity.
inline constexpr const char* kEngineVersion = "0.1.0-M1";

// Hard upper bound on subsystem count enforced at startup. Keeps the
// engine array pre-allocated and deterministic per requirements_spec.md
// §3.1 (Pre-allocation Strategy).
inline constexpr std::size_t kMaxSubsystems = 16;

class Engine {
public:
    Engine() noexcept = default;
    ~Engine() noexcept = default;

    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;

    // Returns the engine version string. Used by the JNI handshake in
    // native-lib.cpp to confirm JNI ↔ native linkage.
    static const char* version() noexcept { return kEngineVersion; }

    // Composes the human-readable environment handshake string surfaced
    // by JNI to the Android layer. Format is stable so the Kotlin side
    // can pattern-match on it during M1 verification.
    static std::string handshakeString() noexcept;

private:
    // Subsystem slots are reserved up to kMaxSubsystems; nothing is
    // allocated or initialized until a later milestone wires up the
    // concrete subsystems (tile provider, parser, renderer, etc.).
    std::uint8_t subsystemSlots_[kMaxSubsystems] = {};
    std::size_t  activeSubsystems_               = 0;
};

} // namespace aviation::core
