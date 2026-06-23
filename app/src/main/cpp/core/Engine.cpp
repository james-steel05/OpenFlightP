// Engine.cpp — Aviation Navigation Engine core façade implementation (M1)
//
// Satisfies: project_plan_scope.md §3 (Core Architecture Topology)
//            requirements_spec.md §3.2 (Requirements Traceability — file tag)
//
// M1 / Step 1 ships only the JNI handshake path. The execution loop,
// subsystem registry, and OpenGL ES context attachment are introduced in
// later milestones (M2+) once the storage and rendering pipelines exist.

#include "core/Engine.hpp"

#include <string>

namespace aviation::core {

std::string Engine::handshakeString() noexcept {
    // Stable, machine-parseable format:
    //   "AviationNavigationEngine/<version> M1-Handshake OK"
    std::string out;
    out.reserve(96);
    out.append("AviationNavigationEngine/");
    out.append(kEngineVersion);
    out.append(" M1-Handshake OK");
    return out;
}

} // namespace aviation::core
