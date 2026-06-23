// OfflineStore.cpp — MBTiles BLOB reader implementation (M2 / Step 2)
//
// Satisfies: H-FR-01 (Offline Storage branch — "Must read tile image BLOBs
//            directly from unencrypted, local SQLite databases adhering to
//            the MBTiles specification.")
//
// Pre-allocates the prepared statement at open() time so the steady-state
// lookup() path performs zero allocations (DO-178C §3.1).

#include "storage/OfflineStore.hpp"

#include "storage/SqliteDb.hpp"

#include <chrono>

namespace aviation::storage {

namespace {
constexpr const char* kSelectSql =
        "SELECT tile_data FROM tiles "
        "WHERE zoom_level = ? AND tile_column = ? AND tile_row = ? "
        "LIMIT 1;";
}

OfflineStore::~OfflineStore() noexcept { close(); }

bool OfflineStore::open(const std::string& mbtilesPath) noexcept {
    close();
    db_   = new SqliteDb();
    stmt_ = new SqliteStmt();

    if (!db_->openReadOnly(mbtilesPath)) {
        close();
        return false;
    }
    if (!stmt_->prepare(*db_, kSelectSql)) {
        close();
        return false;
    }
    return true;
}

void OfflineStore::close() noexcept {
    if (stmt_ != nullptr) { delete stmt_; stmt_ = nullptr; }
    if (db_   != nullptr) { delete db_;   db_   = nullptr; }
}

bool OfflineStore::isOpen() const noexcept {
    return db_ != nullptr && db_->isOpen() && stmt_ != nullptr && stmt_->isPrepared();
}

TileBlob OfflineStore::lookup(const TileKey& k) noexcept {
    TileBlob out;
    if (!isOpen()) return out;

    stmt_->bindInt(1, k.z);
    stmt_->bindInt(2, static_cast<std::int64_t>(k.x));
    stmt_->bindInt(3, static_cast<std::int64_t>(k.y));

    if (stmt_->step()) {
        int blobSize = 0;
        const void* blobData = stmt_->columnBlob(0, &blobSize);
        if (blobData != nullptr && blobSize > 0
                && static_cast<std::size_t>(blobSize) <= kMaxTileBytes) {
            out.bytes.assign(
                    static_cast<const std::uint8_t*>(blobData),
                    static_cast<const std::uint8_t*>(blobData) + blobSize);
            out.lastAccess = std::chrono::steady_clock::now();
        }
    }

    stmt_->reset();
    return out;
}

} // namespace aviation::storage
