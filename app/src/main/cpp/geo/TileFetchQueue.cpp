// TileFetchQueue.cpp — implementation. See TileFetchQueue.hpp for the
// design.

#include "geo/TileFetchQueue.hpp"

#include <algorithm>
#include <utility>

namespace aviation::geo {

bool TileFetchQueue::enqueueRequest(const aviation::storage::TileKey& key,
                                    std::uint64_t generation) noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    if (stop_) return false;
    if (inFlight_.find(key) != inFlight_.end()) {
        // Already pending; the existing generation is whatever it
        // was when first enqueued. Don't update it — the worker
        // will see the original gen and the GL thread will see the
        // current gen; if they differ, the result is dropped.
        return false;
    }
    if (inFlight_.size() >= kMaxInFlight) {
        // Queue full. Drop the new request. The visible-tile set is
        // bounded to 25 (5x5) so this should never fire in practice
        // — the cap exists as a safety net.
        return false;
    }
    inFlight_.emplace(key, generation);
    cv_.notify_one();
    return true;
}

bool TileFetchQueue::tryClaim(aviation::storage::TileKey& outKey,
                              std::uint64_t& outGeneration) noexcept {
    std::unique_lock<std::mutex> lk(mtx_);
    cv_.wait(lk, [this] { return stop_ || !inFlight_.empty(); });
    if (stop_) return false;
    if (inFlight_.empty()) return false;
    // Pop the front of the in-flight map. std::unordered_map
    // iteration order is unspecified but stable until the next
    // insert/erase; the GL thread's enqueue is the only modifier,
    // and we hold the lock, so this is single-threaded by
    // construction. For FIFO we'd need a queue; map is fine
    // because the worker is single-threaded and any order is OK.
    auto it = inFlight_.begin();
    outKey        = it->first;
    outGeneration = it->second;
    inFlight_.erase(it);
    return true;
}

void TileFetchQueue::publishReady(TileReadyEntry entry) noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    if (stop_) return;
    if (entry.generation != generation_) {
        // Stale: the camera moved between enqueue and publish.
        // Drop the entry; the new in-flight + ready entries for
        // the current camera will cover the new view.
        return;
    }
    if (ready_.size() >= kMaxReady) {
        // Drop the oldest. The worker is faster than the GL
        // thread can upload in a spike; we'd rather show fresh
        // tiles than stale ones. (The user's current view is
        // the freshest set, so dropping oldest == furthest
        // from current view.)
        ready_.erase(ready_.begin());
    }
    ready_.push_back(std::move(entry));
    cv_.notify_one();
}

void TileFetchQueue::bumpGeneration() noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    ++generation_;
    // No notify — the worker doesn't care about generation
    // changes; its tryClaim returns the key regardless. Stale
    // ready entries are dropped at drain time.
}

std::uint64_t TileFetchQueue::currentGeneration() const noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    return generation_;
}

void TileFetchQueue::drainReady(
        std::vector<TileReadyEntry>& out) noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& e : ready_) {
        if (e.generation == generation_) {
            out.push_back(std::move(e));
        }
        // else: stale; drop.
    }
    ready_.clear();
    // No notify: the worker will signal on its next publishReady.
    // The GL thread doesn't block on full; it just returns 0 for
    // any not-yet-ready tile and the worker will deliver on the
    // next frame.
}

void TileFetchQueue::stop() noexcept {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        stop_ = true;
    }
    cv_.notify_all();
}

bool TileFetchQueue::stopped() const noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    return stop_;
}

void TileFetchQueue::resetStop() noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    if (stop_) {
        stop_ = false;
        // Wake any waiter. waitForReady() returns on stop_=true; after
        // we clear it, the GL thread will block until something is
        // actually ready, but no spurious wakeups are produced.
    }
}

void TileFetchQueue::waitForReady() noexcept {
    std::unique_lock<std::mutex> lk(mtx_);
    cv_.wait(lk, [this] { return stop_ || !ready_.empty(); });
}

std::size_t TileFetchQueue::inFlightCount() const noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    return inFlight_.size();
}

std::size_t TileFetchQueue::readyCount() const noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    return ready_.size();
}

} // namespace aviation::geo
