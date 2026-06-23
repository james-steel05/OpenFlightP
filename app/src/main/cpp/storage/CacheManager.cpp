// CacheManager.cpp — implementation (M2 / Step 2)
//
// Satisfies: H-FR-01 (Cache Eviction background loop)

#include "storage/CacheManager.hpp"

#include "storage/SessionCache.hpp"
#include "storage/TileTypes.hpp"

#include <chrono>
#include <thread>

#include <android/log.h>

namespace aviation::storage {

namespace {
constexpr const char* kLogTag = "AviationCacheMgr";
}

CacheManager::~CacheManager() noexcept { stop(); }

void CacheManager::start(SessionCache& cache) noexcept {
    if (running_.exchange(true)) return;  // already running
    cache_ = &cache;
    worker_ = std::thread([this] { runLoop(); });
}

void CacheManager::stop() noexcept {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) worker_.join();
    cache_ = nullptr;
}

void CacheManager::runLoop() noexcept {
    // Outer loop exits as soon as running_ is cleared. Each iteration
    // is a single size check + (maybe) eviction + sleep, so even
    // long-running shutdowns don't take more than kCachePollInterval.
    while (running_.load()) {
        if (cache_ != nullptr) {
            const std::size_t sz = cache_->fileSizeBytes();
            if (sz > kCacheMaxBytes) {
                __android_log_print(
                        ANDROID_LOG_WARN, kLogTag,
                        "cache size %zu > 500 MB, evicting to 400 MB", sz);
                if (cache_->evictToSize(kCacheTargetBytes)) {
                    evictions_.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        // Sleep in small slices so shutdown latency is bounded.
        constexpr auto kSlice = std::chrono::milliseconds(100);
        const auto end = std::chrono::steady_clock::now() + kCachePollInterval;
        while (running_.load() && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(kSlice);
        }
    }
}

} // namespace aviation::storage
