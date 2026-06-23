// TileProvider.hpp — hybrid tile router (M2 / Step 2)
//
// Satisfies: H-FR-01 (Data Router — routes (Z,X,Y) sequentially through:
//            Local Offline Store → Session Cache Database → Remote Server
//            Fetch.)

#pragma once

#include "storage/TileTypes.hpp"

namespace aviation::storage {

class OfflineStore;
class SessionCache;
class NetworkFetcher;

class TileProvider {
public:
    TileProvider() noexcept = default;

    TileProvider(const TileProvider&)            = delete;
    TileProvider& operator=(const TileProvider&) = delete;

    // Non-owning — the caller (Engine) owns the lifetimes of the three
    // backends. Pass nullptr for any backend that is unavailable.
    void attach(OfflineStore* offline,
                SessionCache* cache,
                NetworkFetcher* network) noexcept;

    // Resolves a tile. Routing order: offline → cache → network. On a
    // network hit, the bytes are inserted into the session cache before
    // being returned. Returns an empty TileBlob if all three miss.
    TileBlob fetch(const TileKey& k) noexcept;

private:
    OfflineStore*  offline_ = nullptr;
    SessionCache*  cache_   = nullptr;
    NetworkFetcher* net_    = nullptr;
};

} // namespace aviation::storage
