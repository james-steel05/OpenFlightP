// TileProvider.cpp — hybrid tile router (M2 / Step 2)
//
// Satisfies: H-FR-01 (Data Router)
// Steady-state: zero allocations on offline / cache hit.

#include "storage/TileProvider.hpp"

#include "storage/NetworkFetcher.hpp"
#include "storage/OfflineStore.hpp"
#include "storage/SessionCache.hpp"
#include "storage/TileTypes.hpp"

#include <string>

namespace aviation::storage {

void TileProvider::attach(OfflineStore* offline,
                          SessionCache* cache,
                          NetworkFetcher* network) noexcept {
    offline_ = offline;
    cache_   = cache;
    net_     = network;
}

TileBlob TileProvider::fetch(const TileKey& k) noexcept {
    // 1. Offline store — fastest, no I/O amplification.
    if (offline_ != nullptr) {
        TileBlob b = offline_->lookup(k);
        if (!b.bytes.empty()) return b;
    }

    // 2. Session cache — touches the LRU clock on hit.
    if (cache_ != nullptr) {
        TileBlob b = cache_->lookup(k);
        if (!b.bytes.empty()) return b;
    }

    // 3. Network — last resort. Inserted into cache on success.
    if (net_ != nullptr) {
        // The TileProvider is URL-agnostic — it builds the URL from the
        // key. M2 uses the public OpenStreetMap tile convention; the
        // remote server URL is the one knob the engine exposes to the
        // Java layer for production swaps.
        const std::string url = "https://tile.openstreetmap.org/"
                + std::to_string(k.z) + "/"
                + std::to_string(k.x) + "/"
                + std::to_string(k.y) + ".png";
        TileBlob b = net_->fetch(url);
        if (!b.bytes.empty()) {
            if (cache_ != nullptr) {
                cache_->insert(k, b.bytes.data(), b.bytes.size());
            }
            return b;
        }
    }

    return TileBlob{};
}

} // namespace aviation::storage
