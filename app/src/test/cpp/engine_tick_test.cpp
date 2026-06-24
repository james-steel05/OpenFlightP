// engine_tick_test.cpp — host-side verification of Engine::tick.
//
// The host build has no GL, so initGl must return false (and the
// engine must survive the call). tick() must still update frameStats
// when initGl has succeeded logically; but since host initGl fails,
// we exercise the "tick before init" path here. The NDK smoke probe
// exercises tick() after a successful init.

#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/Engine.hpp"

using aviation::core::Engine;
using aviation::core::kEngineVersion;

namespace {
int g_failures = 0;

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)
} // namespace

int main() {
    Engine e;
    CHECK(std::strcmp(Engine::version(), kEngineVersion) == 0,
          "version() matches constant");
    CHECK(Engine::version()[0] != '\0', "version is non-empty");

    // (1) isGlReady() starts false.
    CHECK(!e.isGlReady(), "fresh engine has no GL");

    // (2) tick() before initGl returns false and does not move stats.
    CHECK(!e.tick(16.67), "tick() before init returns false");
    CHECK(e.frameStats().frames == 0,
          "tick before init does not bump frame count");

    // (3) initGl on host (no GL) returns false but does not crash.
    CHECK(!e.initGl(64, 64, nullptr),
          "initGl on host returns false (no GL)");
    CHECK(!e.isGlReady(), "engine still reports !isGlReady()");

    // (4) tick() still returns false (init never succeeded).
    CHECK(!e.tick(16.67), "tick() after failed init returns false");

    // (5) shutdownGl on an engine that never init'd is safe.
    e.shutdownGl();
    CHECK(!e.isGlReady(), "engine still !isGlReady() after shutdownGl");

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "engine_tick_test: all checks passed\n");
    return 0;
}