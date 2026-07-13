// TileCache.hpp — RGBA8 + GL texture LRU with async fetch (Step 8 +
//                Step 13 — async tile fetch worker).
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// A bounded LRU cache of GL texture handles keyed by storage::TileKey.
// The cache no longer fetches bytes synchronously; instead it pushes
// missing keys onto a TileFetchQueue that the TileFetchWorker drains
// on a separate thread. The contract:
//
//   GL thread                          Worker thread
//   ----------                         -------------
//   textureHandle(key)  // cache hit -> handle
//                       // miss+pending -> 0
//   flushReady()        // drain ready -> upload to GL
//                                       enqueueRequest(key, gen)
//                                       tryClaim -> fetch + decode
//                                       publishReady(rgba, w, h)
//
// `flushReady()` MUST be called once per frame BEFORE the renderer's
// draw loop so the just-uploaded handles are visible to
// `textureHandle()` on the same frame. Callers should not depend on
// any given frame having all visible tiles — first frames after a
// pan will return 0 for the in-flight keys and the renderer simply
// skips them (blank tiles in the new area). Subsequent frames see
// the uploaded handles.
//
// The texture upload path is implemented in TileCache.cpp; on the
// Android build it uses real GLES 3 symbols, on the host build the
// GL calls are routed through `host_gl*` no-op stubs so this header
// can be tested without an EGL/GL context.
//
// Project coordinate convention: north-positive latitude, East-positive
// longitude (matches `geometry::kSAFrame{-35, -22, 16, 33}` and the
// slippy inverse projection). Tile keys are interpreted identically by
// Camera::visibleTiles and the storage layer.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <unordered_map>
#include <vector>

#include "storage/TileTypes.hpp"

namespace aviation::geo {

class TileFetchQueue;
class PngDecoder;

class TileCache {
public:
    static constexpr std::size_t kMaxCachedTiles = 64;

    // Construct a cache. `queue` and `decoder` are non-owning; the cache
    // enqueues missing keys onto the queue and the worker (driven by
    // `queue`) decodes the resulting bytes via `decoder`. The pointers
    // must outlive the cache.
    TileCache(TileFetchQueue* queue, PngDecoder* decoder) noexcept;

    // Non-blocking lookup. On cache hit returns the cached handle. On
    // cache miss (and the key is now in-flight on the worker) returns
    // 0; the caller should skip drawing this tile on this frame and
    // try again next frame after `flushReady()` has uploaded whatever
    // the worker finished. The generation is captured at enqueue time
    // so panning-cancelled entries don't pollute the next view.
    std::uint32_t textureHandle(const storage::TileKey& key) noexcept;

    // Drain all currently-ready entries from the worker. Each ready
    // entry becomes a fresh `glGenTextures` + `glTexImage2D` upload
    // and is inserted into the LRU. The function is a no-op on host
    // builds (the test harness doesn't run a worker). MUST be called
    // once per frame before the renderer's draw loop.
    void flushReady() noexcept;

    // Drop everything not in `keep`. O(n).
    void evictExcept(const std::vector<storage::TileKey>& keep) noexcept;

    // Drop everything. Call on context loss.
    void clear() noexcept;

    // Total cached texture count (for status display).
    std::size_t size() const noexcept { return lru_.size(); }

    // Insert (or REPLACE if already present) a texture handle for
    // `key`, evicting the LRU tail if we exceed kMaxCachedTiles.
    // The `onDelete` callback is invoked with the GL texture handle
    // of any entry we evict or replace, so the caller can free it.
    // Public so the LRU-dedupe + eviction contract is testable on
    // the host build (where the GL upload path in flushReady is a
    // no-op). Production code should go through flushReady.
    using TextureDeleter = void(*)(std::uint32_t);
    void insertOrReplace(const storage::TileKey& key,
                         std::uint32_t texture,
                         TextureDeleter onDelete) noexcept;

private:
    struct Entry {
        storage::TileKey        key;
        std::uint32_t           texture;
        std::array<std::uint8_t, 4> dims; // w0,h0,w1,h1 placeholder (not used at host)
    };
    using ListIter = std::list<Entry>::iterator;

    TileFetchQueue* queue_;
    PngDecoder*     decoder_;

    std::list<Entry> lru_;
    std::unordered_map<storage::TileKey, ListIter,
                       storage::TileKeyHash> map_;
};

} // namespace aviation::geo
