// OwnshipStore.hpp — Step 12
//
// Thread-safe ownship state container. The Java side (LocationProvider)
// writes via `setOwnship` from the LocationListener callback thread.
// The C++ side (Engine::tick) reads via `snapshot` from the GL thread.
// A `std::mutex` serialises writes; `snapshot` returns by-value so
// callers see a consistent point-in-time copy.

#pragma once

#include <cstdint>
#include <mutex>

namespace aviation::geo {

struct OwnshipState {
    double lat        = 0.0; // degrees, north-positive
    double lon        = 0.0; // degrees, east-positive
    double headingDeg = 0.0; // degrees, 0=N 90=E; -1.0 = unknown
    double speedMps   = 0.0; // metres per second; 0 if unknown
    bool   valid      = false; // false until first onLocationChanged
};

class OwnshipStore {
public:
    OwnshipStore() = default;

    OwnshipStore(const OwnshipStore&)            = delete;
    OwnshipStore& operator=(const OwnshipStore&) = delete;

    // Thread-safe writer. Idempotent: the latest call wins.
    void setOwnship(double lat, double lon, double headingDeg,
                    double speedMps, bool valid) noexcept;

    // Thread-safe reader. Returns a stack-local copy.
    OwnshipState snapshot() const noexcept;

    // Number of setOwnship() calls since construction. Useful for the
    // "GPS not yet acquired" UI state (count == 0 means no GPS yet).
    std::uint64_t updateCount() const noexcept;

private:
    mutable std::mutex mu_;
    OwnshipState state_{};
    std::uint64_t updateCount_ = 0;
};

} // namespace aviation::geo
