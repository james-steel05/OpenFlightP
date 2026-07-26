// OwnshipStore.cpp — Step 12

#include "geo/OwnshipStore.hpp"

namespace aviation::geo {

void OwnshipStore::setOwnship(double lat, double lon, double headingDeg,
                              double speedMps, bool valid) noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    state_.lat        = lat;
    state_.lon        = lon;
    state_.headingDeg = headingDeg;
    state_.speedMps   = speedMps;
    state_.valid      = valid;
    ++updateCount_;
}

void OwnshipStore::setOwnshipAltitude(double altitudeMSLFt) noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    state_.altitudeMSLFt = altitudeMSLFt;
}

OwnshipState OwnshipStore::snapshot() const noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    return state_;
}

std::uint64_t OwnshipStore::updateCount() const noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    return updateCount_;
}

} // namespace aviation::geo
