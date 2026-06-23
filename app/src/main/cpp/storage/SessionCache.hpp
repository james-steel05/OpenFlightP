// SessionCache.hpp — session_cache.db writer + LRU eviction (M2 / Step 2)
//
// Satisfies: H-FR-01 (Session Cache + Cache Eviction)

#pragma once

#include <cstdint>
#include <string>

#include "storage/TileTypes.hpp"

namespace aviation::storage {

class SqliteDb;
class SqliteStmt;

class SessionCache {
public:
    SessionCache() noexcept = default;
    ~SessionCache() noexcept;

    SessionCache(const SessionCache&)            = delete;
    SessionCache& operator=(const SessionCache&) = delete;

    // Open or create the database at `path` and ensure the schema exists.
    bool open(const std::string& path) noexcept;
    void close() noexcept;
    bool isOpen() const noexcept;

    TileBlob lookup(const TileKey& k) noexcept;
    void     insert(const TileKey& k, const void* data, std::size_t n) noexcept;
    void     touch(const TileKey& k) noexcept;

    // Drops oldest rows (ORDER BY last_access ASC) until the on-disk file
    // is no larger than targetBytes. Returns true if the target was met.
    bool evictToSize(std::size_t targetBytes) noexcept;

    // Best-effort file size from the OS (calls stat()).
    std::size_t fileSizeBytes() const noexcept;

    const std::string& path() const noexcept { return path_; }

private:
    std::string  path_;
    SqliteDb*    db_       = nullptr;
    SqliteStmt*  stmtLookup_      = nullptr;
    SqliteStmt*  stmtInsert_      = nullptr;
    SqliteStmt*  stmtTouch_       = nullptr;
    SqliteStmt*  stmtDeleteOldest_= nullptr;
    SqliteStmt*  stmtCount_       = nullptr;
    SqliteStmt*  stmtSum_         = nullptr;
};

} // namespace aviation::storage
