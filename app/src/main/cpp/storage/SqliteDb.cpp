// SqliteDb.cpp — implementation (M2 / Step 2)
//
// Satisfies: H-FR-01

#include "storage/SqliteDb.hpp"

#include <sqlite3.h>

namespace aviation::storage {

SqliteDb::~SqliteDb() noexcept { close(); }

bool SqliteDb::openReadOnly(const std::string& path) noexcept {
    close();
    if (sqlite3_open_v2(path.c_str(), &handle_,
                        SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        handle_ = nullptr;
        return false;
    }
    return true;
}

bool SqliteDb::openReadWrite(const std::string& path) noexcept {
    close();
    if (sqlite3_open_v2(path.c_str(), &handle_,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        handle_ = nullptr;
        return false;
    }
    // Pragmas chosen for the session cache workload:
    //   journal_mode=WAL  — concurrent reads while the worker thread writes
    //   synchronous=NORMAL — fsync only at checkpoint, not per commit
    //   temp_store=MEMORY — avoid temp-file I/O
    sqlite3_exec(handle_, "PRAGMA journal_mode=WAL;",   nullptr, nullptr, nullptr);
    sqlite3_exec(handle_, "PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);
    sqlite3_exec(handle_, "PRAGMA temp_store=MEMORY;",  nullptr, nullptr, nullptr);
    return true;
}

void SqliteDb::close() noexcept {
    if (handle_ != nullptr) {
        sqlite3_close_v2(handle_);
        handle_ = nullptr;
    }
}

const char* SqliteDb::lastError() const noexcept {
    return handle_ != nullptr ? sqlite3_errmsg(handle_) : "db-not-open";
}

// ---- SqliteStmt ---------------------------------------------------------

SqliteStmt::~SqliteStmt() noexcept { finalize(); }

bool SqliteStmt::prepare(SqliteDb& db, const char* sql) noexcept {
    finalize();
    if (sqlite3_prepare_v2(db.raw(), sql, -1, &stmt_, nullptr) != SQLITE_OK) {
        stmt_ = nullptr;
        return false;
    }
    db_ = db.raw();
    return true;
}

void SqliteStmt::finalize() noexcept {
    if (stmt_ != nullptr) {
        sqlite3_finalize(stmt_);
        stmt_ = nullptr;
    }
    db_ = nullptr;
}

bool SqliteStmt::step() noexcept {
    if (stmt_ == nullptr) return false;
    const int rc = sqlite3_step(stmt_);
    if (rc == SQLITE_ROW)  return true;
    if (rc == SQLITE_DONE) return false;
    return false;  // error — surfaced via lastError()
}

void SqliteStmt::reset() noexcept {
    if (stmt_ != nullptr) {
        sqlite3_reset(stmt_);
        sqlite3_clear_bindings(stmt_);
    }
}

void SqliteStmt::bindInt(int idx, std::int64_t v) noexcept {
    if (stmt_ != nullptr) sqlite3_bind_int64(stmt_, idx, v);
}

void SqliteStmt::bindBlob(int idx, const void* data, std::size_t bytes) noexcept {
    if (stmt_ != nullptr) {
        // SQLITE_TRANSIENT — sqlite copies; safe across the call.
        sqlite3_bind_blob(stmt_, idx, data, static_cast<int>(bytes), SQLITE_TRANSIENT);
    }
}

void SqliteStmt::bindText(int idx, const char* text, std::size_t bytes) noexcept {
    if (stmt_ != nullptr) {
        sqlite3_bind_text(stmt_, idx, text, static_cast<int>(bytes), SQLITE_TRANSIENT);
    }
}

const void* SqliteStmt::columnBlob(int idx, int* outSize) noexcept {
    if (stmt_ == nullptr) { if (outSize) *outSize = 0; return nullptr; }
    if (outSize) *outSize = sqlite3_column_bytes(stmt_, idx);
    return sqlite3_column_blob(stmt_, idx);
}

std::int64_t SqliteStmt::columnInt64(int idx) noexcept {
    if (stmt_ == nullptr) return 0;
    return sqlite3_column_int64(stmt_, idx);
}

std::string SqliteStmt::columnText(int idx) noexcept {
    if (stmt_ == nullptr) return {};
    const unsigned char* txt = sqlite3_column_text(stmt_, idx);
    if (txt == nullptr) return {};
    return std::string(reinterpret_cast<const char*>(txt));
}

const char* SqliteStmt::lastError() const noexcept {
    if (db_ == nullptr) return "stmt-not-prepared";
    return sqlite3_errmsg(db_);
}

} // namespace aviation::storage
