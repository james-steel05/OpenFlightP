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
        //
        // TileKey.y uses the MBTiles (TMS) bottom-up convention (y=0 at
        // the south). OSM (Slippy Map) uses top-down (y=0 at the north).
        // The two differ by `slippyY = (2^z - 1) - tmsY`. Without the
        // flip we'd fetch OSM tiles for the *opposite* hemisphere, which
        // is the visible-tile "strips at wrong latitudes" bug at low zoom
        // (no cache miss at zoom 10 hides it because the cache was filled
        // with correctly-flipped values via the regional downloader).
        const long nTilesZ = (k.z >= 0 && k.z <= 30)
            ? (1L << k.z) : 0L;
        const long slippyY = nTilesZ > 0L
            ? (nTilesZ - 1L - static_cast<long>(k.y))
            : static_cast<long>(k.y);
        const std::string url = "https://tile.openstreetmap.org/"
                + std::to_string(k.z) + "/"
                + std::to_string(k.x) + "/"
                + std::to_string(slippyY) + ".png";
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
