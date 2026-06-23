// CacheManager.hpp — background LRU eviction thread (M2 / Step 2)
//
// Satisfies: H-FR-01 (Cache Eviction — "triggers when the file system
//            size threshold crosses 500 MB, executing background
//            cleanup queries down to 400 MB")

#pragma once

#include <atomic>
#include <cstddef>
#include <thread>

#include "storage/TileTypes.hpp"

namespace aviation::storage {

class SessionCache;

class CacheManager {
public:
    CacheManager() noexcept = default;
    ~CacheManager() noexcept;

    CacheManager(const CacheManager&)            = delete;
    CacheManager& operator=(const CacheManager&) = delete;

    // Starts the background poller. The poller checks the file size
    // every kCachePollInterval; if > kCacheMaxBytes it calls
    // cache.evictToSize(kCacheTargetBytes).
    void start(SessionCache& cache) noexcept;
    void stop() noexcept;

    // For tests / status display.
    bool isRunning() const noexcept { return running_.load(); }
    std::size_t evictionsPerformed() const noexcept { return evictions_.load(); }

private:
    void runLoop() noexcept;

    SessionCache*     cache_     = nullptr;
    std::thread       worker_;
    std::atomic<bool> running_{false};
    std::atomic<std::size_t> evictions_{0};
};

} // namespace aviation::storage
