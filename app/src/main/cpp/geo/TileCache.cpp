// TileCache.cpp — RGBA8 + GL texture LRU (Step 8)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)

#include "geo/TileCache.hpp"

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

TileCache::TileCache(Loader loader) noexcept : loader_(std::move(loader)) {}

std::uint32_t TileCache::textureHandle(const storage::TileKey& key) noexcept {
    auto it = map_.find(key);
    if (it != map_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);
        return it->second->texture;
    }
    std::vector<std::uint8_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (!loader_(key, rgba, w, h) || rgba.empty()) return 0;
    glBindTexture(0x0DE1 /*GL_TEXTURE_2D*/, 0);
    // Real GL ES signature: glGenTextures(GLsizei n, GLuint* textures).
    // The host stub wraps the same call with a single handle return.
    std::uint32_t tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(0x0DE1, tex);
    glTexImage2D(0x0DE1, 0, 0x1908 /*GL_RGBA*/, static_cast<int>(w),
                 static_cast<int>(h), 0, 0x1908, 0x1401 /*GL_UNSIGNED_BYTE*/,
                 rgba.data());

    Entry e{key, tex, {}};
    lru_.push_front(std::move(e));
    map_[key] = lru_.begin();
    if (lru_.size() > kMaxCachedTiles) {
        auto last = std::prev(lru_.end());
        const std::uint32_t doomed = last->texture;
        glDeleteTextures(1, &doomed);
        map_.erase(last->key);
        lru_.erase(last);
    }
    return tex;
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
