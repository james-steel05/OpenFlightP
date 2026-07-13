// TileCache.cpp — RGBA8 + GL texture LRU with async fetch (Step 8 +
//                Step 13 — async tile fetch worker).
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)

#include "geo/TileCache.hpp"

#include "geo/PngDecoder.hpp"
#include "geo/TileFetchQueue.hpp"

#if defined(AVIATION_HOST_BUILD)
#include "test_helpers.hpp"
#endif
#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#endif
#include <cstring>
#include <utility>

#if !defined(AVIATION_HOST_BUILD)
#include <GLES3/gl3.h>
#else
// Map GL symbols to host stubs (Step 8 / Task 4).
#define glGenTextures   host_glGenTextures
#define glDeleteTextures host_glDeleteTextures
#define glBindTexture   host_glBindTexture
#define glTexImage2D    host_glTexImage2D
extern "C" {
void host_glGenTextures(std::int32_t n, std::uint32_t* textures);
void host_glDeleteTextures(std::int32_t n, const std::uint32_t* textures);
void host_glBindTexture(std::uint32_t, std::uint32_t);
void host_glTexImage2D(std::uint32_t, int, int, int, int, int,
                       std::uint32_t, std::uint32_t, const void*);
}
#endif

namespace aviation::geo {

namespace {

// Upload one decoded RGBA buffer to a fresh GL texture and insert the
// resulting handle into `lru_` + `map_`. Returns the new handle. The
// upload is a no-op on host (stubs only).
std::uint32_t uploadTexture(const storage::TileKey& key,
                            const std::uint8_t* rgba,
                            std::uint32_t w, std::uint32_t h) noexcept {
    glBindTexture(0x0DE1 /*GL_TEXTURE_2D*/, 0);
    std::uint32_t tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(0x0DE1, tex);
#if !defined(AVIATION_HOST_BUILD)
    // Set texture parameters BEFORE glTexImage2D.
    // Default GL_TEXTURE_MIN_FILTER is GL_NEAREST_MIPMAP_LINEAR which
    // requires mipmaps — we don't generate them, so explicitly set
    // GL_LINEAR to avoid undefined/binary texture sampling.
    glTexParameteri(0x0DE1, 0x2801 /*GL_TEXTURE_MIN_FILTER*/, 0x2601 /*GL_LINEAR*/);
    glTexParameteri(0x0DE1, 0x2800 /*GL_TEXTURE_MAG_FILTER*/, 0x2601 /*GL_LINEAR*/);
    glTexParameteri(0x0DE1, 0x2802 /*GL_TEXTURE_WRAP_S*/, 0x812F /*GL_CLAMP_TO_EDGE*/);
    glTexParameteri(0x0DE1, 0x2803 /*GL_TEXTURE_WRAP_T*/, 0x812F /*GL_CLAMP_TO_EDGE*/);
#endif
    glTexImage2D(0x0DE1, 0, 0x1908 /*GL_RGBA*/, static_cast<int>(w),
                 static_cast<int>(h), 0, 0x1908, 0x1401 /*GL_UNSIGNED_BYTE*/,
                 rgba);
#if !defined(AVIATION_HOST_BUILD)
    GLenum glErr = glGetError();
    if (glErr != GL_NO_ERROR) {
        __android_log_print(ANDROID_LOG_ERROR, "TileCache",
                            "glTexImage2D error: 0x%x w=%u h=%u", glErr, w, h);
    }
#endif
    (void)key;
    return tex;
}

} // namespace

TileCache::TileCache(TileFetchQueue* queue, PngDecoder* decoder) noexcept
    : queue_(queue), decoder_(decoder) {}

std::uint32_t TileCache::textureHandle(const storage::TileKey& key) noexcept {
    auto it = map_.find(key);
    if (it != map_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);
        return it->second->texture;
    }
    // Cache miss. Enqueue the request so the worker can fetch + decode
    // off the GL thread. The worker's publishReady will be drained by
    // the next flushReady() call. Returns 0 here so the renderer skips
    // the draw this frame.
#if !defined(AVIATION_HOST_BUILD)
    if (queue_ != nullptr) {
        queue_->enqueueRequest(key, queue_->currentGeneration());
    }
#endif
    return 0;
}

void TileCache::flushReady() noexcept {
#if !defined(AVIATION_HOST_BUILD)
    if (queue_ == nullptr) return;
    std::vector<TileReadyEntry> ready;
    queue_->drainReady(ready);
    for (auto& e : ready) {
        // The worker has already decoded bytes into e.rgba. Upload to a
        // fresh texture. (No need to re-decode here — the worker
        // already used the decoder_ pointer.)
        const std::uint32_t tex = uploadTexture(
                e.key, e.rgba.data(), e.w, e.h);

        // On-device GL delete. (The host stubs in gl_host_stub.cpp
        // just track the count, so this is harmless there too.)
        insertOrReplace(e.key, tex, [](std::uint32_t t) {
#if !defined(AVIATION_HOST_BUILD)
            glDeleteTextures(1, &t);
#else
            (void)t;
#endif
        });
    }
#endif
}

void TileCache::insertOrReplace(const storage::TileKey& key,
                                std::uint32_t texture,
                                TextureDeleter onDelete) noexcept {
    // If the key is already in the LRU (e.g. the user panned back to
    // a previously-fetched tile, or a stale result beat the fresh one
    // to the drain), free the old GL texture handle before installing
    // the new one. Without this, every re-fetch leaks one GL texture
    // and the LRU grows unbounded with dead entries — eventually
    // starving the GL driver and producing the "tiles flashing" /
    // "slow loading" symptoms the user reported.
    auto it = map_.find(key);
    if (it != map_.end()) {
        onDelete(it->second->texture);
        lru_.erase(it->second);
        map_.erase(it);
    }
    Entry en{key, texture, {}};
    lru_.push_front(std::move(en));
    map_[key] = lru_.begin();
    if (lru_.size() > kMaxCachedTiles) {
        auto last = std::prev(lru_.end());
        onDelete(last->texture);
        map_.erase(last->key);
        lru_.erase(last);
    }
}

void TileCache::evictExcept(const std::vector<storage::TileKey>& keep) noexcept {
    for (auto it = lru_.begin(); it != lru_.end(); ) {
        bool found = false;
        for (const auto& k : keep) { if (k == it->key) { found = true; break; } }
        if (!found) {
            const std::uint32_t doomed = it->texture;
            glDeleteTextures(1, &doomed);
            map_.erase(it->key);
            it = lru_.erase(it);
        } else {
            ++it;
        }
    }
}

void TileCache::clear() noexcept {
    for (auto& e : lru_) {
        const std::uint32_t doomed = e.texture;
        glDeleteTextures(1, &doomed);
    }
    lru_.clear();
    map_.clear();
}

} // namespace aviation::geo
