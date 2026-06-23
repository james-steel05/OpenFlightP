// SqliteDb.hpp — thin RAII wrapper over sqlite3 (M2 / Step 2)
//
// Satisfies: H-FR-01 (offline store + session cache use this to talk to SQLite)

#pragma once

#include <cstdint>
#include <string>

struct sqlite3;
struct sqlite3_stmt;

namespace aviation::storage {

class SqliteStmt;  // forward

class SqliteDb {
public:
    SqliteDb() noexcept = default;
    ~SqliteDb() noexcept;

    SqliteDb(const SqliteDb&)            = delete;
    SqliteDb& operator=(const SqliteDb&) = delete;

    bool openReadOnly(const std::string& path) noexcept;
    bool openReadWrite(const std::string& path) noexcept;
    void close() noexcept;
    bool isOpen() const noexcept { return handle_ != nullptr; }
    sqlite3* raw() const noexcept { return handle_; }

    // Returns the last sqlite error message for logging.
    const char* lastError() const noexcept;

private:
    sqlite3* handle_ = nullptr;
};

// One prepared statement — bound parameters + stepping. Holds a non-owning
// reference to its parent SqliteDb; the parent must outlive the statement.
class SqliteStmt {
public:
    SqliteStmt() noexcept = default;
    ~SqliteStmt() noexcept;

    SqliteStmt(const SqliteStmt&)            = delete;
    SqliteStmt& operator=(const SqliteStmt&) = delete;

    bool prepare(SqliteDb& db, const char* sql) noexcept;
    void finalize() noexcept;
    bool isPrepared() const noexcept { return stmt_ != nullptr; }

    // Execute one step. Returns true on ROW, false on DONE or error.
    bool step() noexcept;

    // Reset the statement so it can be re-executed (binds preserved).
    void reset() noexcept;

    void bindInt(int idx, std::int64_t v) noexcept;
    void bindBlob(int idx, const void* data, std::size_t bytes) noexcept;
    void bindText(int idx, const char* text, std::size_t bytes) noexcept;

    // Read column N (0-based). All return size via *outSize.
    const void* columnBlob(int idx, int* outSize) noexcept;
    std::int64_t columnInt64(int idx) noexcept;
    std::string  columnText(int idx) noexcept;

    const char* lastError() const noexcept;

private:
    sqlite3*       db_   = nullptr;   // non-owning
    sqlite3_stmt*  stmt_ = nullptr;
};

} // namespace aviation::storage
