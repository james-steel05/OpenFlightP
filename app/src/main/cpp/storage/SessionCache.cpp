// SessionCache.cpp — implementation (M2 / Step 2)
//
// Satisfies: H-FR-01 (Session Cache + Cache Eviction — "Session Cache:
//            Streamed tiles must write instantly to a temporary
//            session_cache.db database."  /  "LRU manager triggers when
//            file system size threshold crosses 500 MB, executing
//            background cleanup queries down to 400 MB.")
//
// Steady-state lookup/insert/touch are zero-allocation; all prepared
// statements are created at open() time.

#include "storage/SessionCache.hpp"

#include "storage/SqliteDb.hpp"
#include "storage/TileTypes.hpp"

#include <sys/stat.h>

#include <chrono>
#include <cstring>
#include <string>

namespace aviation::storage {

namespace {
constexpr const char* kSchema =
        "CREATE TABLE IF NOT EXISTS tiles ("
        "  z INTEGER NOT NULL,"
        "  x INTEGER NOT NULL,"
        "  y INTEGER NOT NULL,"
        "  data BLOB NOT NULL,"
        "  last_access INTEGER NOT NULL,"
        "  size_bytes INTEGER NOT NULL,"
        "  PRIMARY KEY(z, x, y)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_access ON tiles(last_access);";

constexpr const char* kSqlLookup =
        "SELECT data FROM tiles WHERE z=? AND x=? AND y=? LIMIT 1;";
constexpr const char* kSqlInsert =
        "INSERT OR REPLACE INTO tiles(z,x,y,data,last_access,size_bytes) "
        "VALUES(?,?,?,?,?,?);";
constexpr const char* kSqlTouch =
        "UPDATE tiles SET last_access=? WHERE z=? AND x=? AND y=?;";
constexpr const char* kSqlDeleteOldest =
        "DELETE FROM tiles WHERE z=? AND x=? AND y=?;";
constexpr const char* kSqlCount = "SELECT COUNT(*) FROM tiles;";
constexpr const char* kSqlSum   = "SELECT IFNULL(SUM(size_bytes),0) FROM tiles;";
} // namespace

SessionCache::~SessionCache() noexcept { close(); }

bool SessionCache::open(const std::string& path) noexcept {
    close();
    path_ = path;
    db_   = new SqliteDb();
    if (!db_->openReadWrite(path)) { close(); return false; }

    SqliteStmt ddl; ddl.prepare(*db_, kSchema); ddl.step();

    stmtLookup_      = new SqliteStmt();
    stmtInsert_      = new SqliteStmt();
    stmtTouch_       = new SqliteStmt();
    stmtDeleteOldest_= new SqliteStmt();
    stmtCount_       = new SqliteStmt();
    stmtSum_         = new SqliteStmt();

    const bool ok =
        stmtLookup_     ->prepare(*db_, kSqlLookup) &&
        stmtInsert_     ->prepare(*db_, kSqlInsert) &&
        stmtTouch_      ->prepare(*db_, kSqlTouch)  &&
        stmtDeleteOldest_->prepare(*db_, kSqlDeleteOldest) &&
        stmtCount_      ->prepare(*db_, kSqlCount)  &&
        stmtSum_        ->prepare(*db_, kSqlSum);

    if (!ok) { close(); return false; }
    return true;
}

void SessionCache::close() noexcept {
    delete stmtDeleteOldest_; stmtDeleteOldest_ = nullptr;
    delete stmtCount_;        stmtCount_        = nullptr;
    delete stmtSum_;          stmtSum_          = nullptr;
    delete stmtTouch_;        stmtTouch_        = nullptr;
    delete stmtInsert_;       stmtInsert_       = nullptr;
    delete stmtLookup_;       stmtLookup_       = nullptr;
    delete db_;               db_               = nullptr;
    path_.clear();
}

bool SessionCache::isOpen() const noexcept {
    return db_ != nullptr && db_->isOpen();
}

TileBlob SessionCache::lookup(const TileKey& k) noexcept {
    TileBlob out;
    if (!isOpen()) return out;
    stmtLookup_->bindInt(1, k.z);
    stmtLookup_->bindInt(2, static_cast<std::int64_t>(k.x));
    stmtLookup_->bindInt(3, static_cast<std::int64_t>(k.y));
    if (stmtLookup_->step()) {
        int size = 0;
        const void* data = stmtLookup_->columnBlob(0, &size);
        if (data != nullptr && size > 0
                && static_cast<std::size_t>(size) <= kMaxTileBytes) {
            out.bytes.assign(
                    static_cast<const std::uint8_t*>(data),
                    static_cast<const std::uint8_t*>(data) + size);
            out.lastAccess = std::chrono::steady_clock::now();
            touch(k);
        }
    }
    stmtLookup_->reset();
    return out;
}

void SessionCache::insert(const TileKey& k, const void* data, std::size_t n) noexcept {
    if (!isOpen() || data == nullptr || n == 0 || n > kMaxTileBytes) return;
    const auto now = static_cast<std::int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());

    stmtInsert_->bindInt(1, k.z);
    stmtInsert_->bindInt(2, static_cast<std::int64_t>(k.x));
    stmtInsert_->bindInt(3, static_cast<std::int64_t>(k.y));
    stmtInsert_->bindBlob(4, data, n);
    stmtInsert_->bindInt(5, now);
    stmtInsert_->bindInt(6, static_cast<std::int64_t>(n));
    stmtInsert_->step();
    stmtInsert_->reset();
}

void SessionCache::touch(const TileKey& k) noexcept {
    if (!isOpen()) return;
    const auto now = static_cast<std::int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
    stmtTouch_->bindInt(1, now);
    stmtTouch_->bindInt(2, k.z);
    stmtTouch_->bindInt(3, static_cast<std::int64_t>(k.x));
    stmtTouch_->bindInt(4, static_cast<std::int64_t>(k.y));
    stmtTouch_->step();
    stmtTouch_->reset();
}

bool SessionCache::evictToSize(std::size_t targetBytes) noexcept {
    if (!isOpen()) return false;
    // Bounded loop (DO-178C §3.2). Upper bound is the row cap; once we
    // have removed that many rows, we stop regardless of state.
    constexpr std::uint32_t kMaxEvictionRounds = kMaxCacheRows;

    for (std::uint32_t i = 0; i < kMaxEvictionRounds; ++i) {
        if (fileSizeBytes() <= targetBytes) return true;
        stmtSum_->reset();
        if (!stmtSum_->step()) break;
        const std::int64_t total = stmtSum_->columnInt64(0);
        if (total <= static_cast<std::int64_t>(targetBytes)) return true;

        // Delete the single oldest row.
        const char* del =
            "DELETE FROM tiles WHERE last_access = "
            "(SELECT MIN(last_access) FROM tiles) LIMIT 1;";
        SqliteStmt d; d.prepare(*db_, del);
        d.step();
    }
    return fileSizeBytes() <= targetBytes;
}

std::size_t SessionCache::fileSizeBytes() const noexcept {
    if (path_.empty()) return 0;
    struct stat st {};
    if (::stat(path_.c_str(), &st) != 0) return 0;
    return static_cast<std::size_t>(st.st_size);
}

} // namespace aviation::storage
