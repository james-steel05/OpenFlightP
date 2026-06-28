// ownship_store_test.cpp — Step 12 / Task 1
//
// Verifies OwnshipStore round-trip, concurrent writers, and snapshot
// by-value semantics.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

#include "geo/OwnshipStore.hpp"

using aviation::geo::OwnshipState;
using aviation::geo::OwnshipStore;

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
    // (1) Initial state is invalid (all zero / valid=false).
    {
        OwnshipStore s;
        OwnshipState snap = s.snapshot();
        CHECK(std::fabs(snap.lat - 0.0) < 1e-9, "initial lat is 0.0");
        CHECK(std::fabs(snap.lon - 0.0) < 1e-9, "initial lon is 0.0");
        CHECK(std::fabs(snap.headingDeg - 0.0) < 1e-9, "initial headingDeg is 0.0");
        CHECK(std::fabs(snap.speedMps - 0.0) < 1e-9, "initial speedMps is 0.0");
        CHECK(snap.valid == false, "initial valid is false");
        CHECK(s.updateCount() == 0u, "initial updateCount is 0");
    }

    // (2) Round-trip preserves all fields.
    {
        OwnshipStore s;
        s.setOwnship(-26.1392, 28.2460, 90.5, 12.34, true);
        OwnshipState snap = s.snapshot();
        CHECK(std::fabs(snap.lat - (-26.1392)) < 1e-9, "round-trip lat");
        CHECK(std::fabs(snap.lon - 28.2460)    < 1e-9, "round-trip lon");
        CHECK(std::fabs(snap.headingDeg - 90.5) < 1e-9, "round-trip headingDeg");
        CHECK(std::fabs(snap.speedMps - 12.34)  < 1e-9, "round-trip speedMps");
        CHECK(snap.valid == true, "round-trip valid");
        CHECK(s.updateCount() == 1u, "updateCount after 1 setOwnship");
    }

    // (3) setOwnship(false) clears the valid flag (and overwrites fields).
    {
        OwnshipStore s;
        s.setOwnship(-26.0, 28.0, 90.0, 10.0, true);
        if (s.snapshot().valid != true) {
            std::fprintf(stderr, "FAIL: precondition valid==true (line %d)\n", __LINE__);
            ++g_failures;
        }
        s.setOwnship(0.0, 0.0, 0.0, 0.0, false);
        OwnshipState snap = s.snapshot();
        CHECK(snap.valid == false, "setOwnship(false) clears valid flag");
        CHECK(std::fabs(snap.lat - 0.0) < 1e-9, "setOwnship(false) lat");
        CHECK(std::fabs(snap.lon - 0.0) < 1e-9, "setOwnship(false) lon");
    }

    // (4) updateCount increments per setOwnship call.
    {
        OwnshipStore s;
        for (std::uint64_t i = 0; i < 7; ++i) s.setOwnship(0, 0, 0, 0, true);
        CHECK(s.updateCount() == 7u, "updateCount is 7 after 7 setOwnship calls");
    }

    // (5) Concurrent writers do not corrupt state.
    {
        OwnshipStore s;
        constexpr int kThreads = 10;
        constexpr int kIters   = 1000;
        std::atomic<bool> startGate{false};
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&s, t, &startGate]() {
                while (!startGate.load(std::memory_order_acquire)) {}
                for (int i = 0; i < kIters; ++i) {
                    // Each thread writes a unique lat/lon. After all writes
                    // complete, the store's snapshot must reflect a valid
                    // pair (no torn read).
                    double lat = static_cast<double>(t) + static_cast<double>(i) * 0.001;
                    double lon = 28.0 + static_cast<double>(i) * 0.001;
                    s.setOwnship(lat, lon, 0.0, 0.0, true);
                }
            });
        }
        startGate.store(true, std::memory_order_release);
        for (auto& th : threads) th.join();
        OwnshipState snap = s.snapshot();
        CHECK(snap.valid == true, "concurrent: snapshot valid");
        // Total updates: kThreads * kIters.
        CHECK(s.updateCount() ==
              static_cast<std::uint64_t>(kThreads * kIters),
              "concurrent: updateCount == kThreads * kIters");
        // The snapshot lat must be one of the values a thread wrote (i.e.
        // not a torn lat/lon that doesn't match any thread's write). We
        // just check that the lat is finite and in a plausible range.
        CHECK(std::isfinite(snap.lat), "concurrent: lat is finite");
        CHECK(snap.lat >= 0.0, "concurrent: lat >= 0");
        CHECK(snap.lat < static_cast<double>(kThreads),
              "concurrent: lat < kThreads");
        CHECK(snap.lon >= 28.0, "concurrent: lon >= 28.0");
    }

    // (6) Snapshot returns by value (no aliasing).
    {
        OwnshipStore s;
        s.setOwnship(-26.0, 28.0, 90.0, 10.0, true);
        OwnshipState a = s.snapshot();
        // Mutate the store after the snapshot.
        s.setOwnship(-27.0, 29.0, 180.0, 20.0, true);
        OwnshipState b = s.snapshot();
        // The first snapshot must not have been mutated by the second write.
        CHECK(std::fabs(a.lat - (-26.0)) < 1e-9, "snapshot-by-value: a.lat");
        CHECK(std::fabs(a.lon - 28.0)    < 1e-9, "snapshot-by-value: a.lon");
        CHECK(std::fabs(b.lat - (-27.0)) < 1e-9, "snapshot-by-value: b.lat");
        CHECK(std::fabs(b.lon - 29.0)    < 1e-9, "snapshot-by-value: b.lon");
    }

    if (g_failures) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "ownship_store_test: all checks passed\n");
    return 0;
}
