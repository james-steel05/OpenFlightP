// OfflineStore.hpp — MBTiles BLOB reader (M2 / Step 2)
//
// Satisfies: H-FR-01 (Offline Storage branch)

#pragma once

#include <cstdint>
#include <string>

#include "storage/TileTypes.hpp"

namespace aviation::storage {

class SqliteDb;     // fwd
class SqliteStmt;   // fwd

class OfflineStore {
public:
    OfflineStore() noexcept = default;
    ~OfflineStore() noexcept;

    OfflineStore(const OfflineStore&)            = delete;
    OfflineStore& operator=(const OfflineStore&) = delete;

    bool open(const std::string& mbtilesPath) noexcept;
    void close() noexcept;
    bool isOpen() const noexcept;

    // Returns an empty TileBlob if the tile is missing or the DB errors.
    TileBlob lookup(const TileKey& k) noexcept;

private:
    // PIMPL-light: owned by-value pointers to keep the header sqlite-free.
    SqliteDb*   db_   = nullptr;
    SqliteStmt* stmt_ = nullptr;
};

} // namespace aviation::storage
