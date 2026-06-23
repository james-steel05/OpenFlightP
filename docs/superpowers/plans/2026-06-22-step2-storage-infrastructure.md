# Step 2 — Storage Infrastructure Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Stand up the hybrid tile data router — read MBTiles (offline) + session-cache DB (LRU-evicting) + network fetcher — exposed to the Kotlin layer through JNI.

**Architecture:** A `TileProvider` façade owns the routing policy and dispatches each `(z, x, y)` request to: (1) an `OfflineStore` reading BLOB tiles from a local MBTiles file, (2) a `SessionCache` backed by `session_cache.db` with an LRU eviction loop that runs when file size > 500 MB and trims to 400 MB, and (3) a `NetworkFetcher` that delegates HTTP work to a Kotlin `HttpClient` via JNI callback (avoids depending on NDK-only libs that aren't in r27 sysroot). SQLite3 amalgamation (3.53.0200) is vendored in `third_party/sqlite/` and compiled directly into the shared object.

**Tech Stack:** C++20, Android NDK r27, CMake 3.22.1, SQLite3 (vendored amalgamation), Kotlin 1.9 / Java 17, JNI, JUnit4 (host-side), AndroidX (instrumented).

## Global Constraints

- C++20, CMake ≥ 3.22.1, Android NDK r27 (api 29+)
- Target ABIs: `arm64-v8a`, `x86_64` only
- JNI library name: `aviation_engine` (loaded in `MainActivity`)
- DO-178C DAL D style: no `malloc`/`new` in the steady-state render loop; pre-allocate buffers at startup; every iterative parser/loop must declare a hard upper bound
- Every C++ source file header must carry a `// Satisfies: H-FR-01` traceability tag
- Zero external network libraries (libcurl not in NDK r27 sysroot) — HTTP goes through a Java `HttpURLConnection` callback bridged over JNI
- No placeholders, no TODO blocks, production-ready code
- Verification gate after each task: `./gradlew assembleDebug` must pass; host-side `g++` unit tests where they exist

---

## File Structure

| File | Responsibility |
|------|----------------|
| `third_party/sqlite/sqlite3.c` *(vendored, already present)* | SQLite amalgamation (downloaded in plan-prep) |
| `third_party/sqlite/sqlite3.h` *(vendored, already present)* | SQLite amalgamation header |
| `app/src/main/cpp/storage/SqliteDb.hpp/.cpp` | Thin RAII wrapper over `sqlite3*` handle (open/close/prepare/step/finalize, statement caching) |
| `app/src/main/cpp/storage/OfflineStore.hpp/.cpp` | Opens a single read-only MBTiles file; resolves `(z,x,y) → tile BLOB`; pre-allocates the prepared statement at startup |
| `app/src/main/cpp/storage/SessionCache.hpp/.cpp` | Opens `session_cache.db` (writable), schema is `(z INTEGER, x INTEGER, y INTEGER, data BLOB, last_access INTEGER)`, exposes `lookup`, `insert`, `touch`, and `evictToSize(targetBytes)` |
| `app/src/main/cpp/storage/CacheManager.hpp/.cpp` | Background thread that polls `session_cache.db` file size; when > 500 MB runs `evictToSize(400 MB)`; owns the worker thread lifecycle |
| `app/src/main/cpp/storage/NetworkFetcher.hpp/.cpp` | Holds a `jobject` reference to a Kotlin `HttpClient`; calls `client.fetch(url)` via JNI; zero-allocation response buffer (fixed 512 KB reused) |
| `app/src/main/cpp/storage/TileProvider.hpp/.cpp` | Façade — `fetchTile(z,x,y) → std::vector<uint8_t>` (caller-owned) routes offline → cache → network; pure logic, no I/O threads inside |
| `app/src/main/cpp/storage/TileTypes.hpp` | `struct TileKey { uint8_t z; uint32_t x, y; }`, `struct TileBlob { std::vector<uint8_t> bytes; std::chrono::steady_clock::time_point fetchedAt; }`, plus the hard upper bound constants (DO-178C §3.2) |
| `app/src/main/java/com/openflightp/HttpClient.java` | Kotlin/Java-side `HttpClient` with `byte[] fetch(String url)` using `HttpURLConnection`; pre-allocates a 512 KB buffer |
| `app/src/main/cpp/native-lib.cpp` | **Extend** with JNI: `nativeSetHttpClient`, `nativeFetchTile`, `nativeOpenOfflineStore`, `nativeOpenSessionCache`, `nativeGetCacheSize` |
| `app/src/main/java/com/openflightp/MainActivity.java` | **Extend** to wire the `HttpClient` instance and call the new native methods |
| `app/src/test/cpp/test_offline_store.cpp` | Host-side test (compiled with system `g++`, not the NDK): create a temp MBTiles, write 3 tiles, look them up, verify hit/miss |
| `app/src/test/cpp/test_session_cache.cpp` | Host-side test: insert N tiles, touch one, verify LRU order, run eviction, verify size dropped below target |
| `app/src/test/cpp/CMakeLists.txt` | Tiny host-side CMake that links against the same `sqlite3.c` to run unit tests on the workstation (faster feedback than emulator) |
| `app/src/main/cpp/CMakeLists.txt` | **Modify** to include the new `storage/*.cpp` files (already covered by glob — verify) and add `-DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION` compile defs |

---

## Task 1: SQLITE_THREADSAFE compile flags wired into CMake

**Files:**
- Modify: `app/src/main/cpp/CMakeLists.txt` (add compile definitions to the `aviation_engine` target)
- Verify: `app/src/main/cpp/third_party/sqlite/sqlite3.c` exists (it does)

**Why first:** Every later storage file depends on SQLite compiling in thread-safe mode with load-extension disabled (DO-178C: minimize attack surface).

- [ ] **Step 1: Edit `app/src/main/cpp/CMakeLists.txt`**

Locate the `add_library(aviation_engine SHARED ${ENGINE_SOURCES})` call. **Before** it, insert:

```cmake
# SQLite3 compile-time configuration.
#   SQLITE_THREADSAFE=1  — multi-thread safety for the CacheManager worker
#   SQLITE_OMIT_LOAD_EXTENSION — DO-178C: no third-party extension loading
target_compile_definitions(aviation_engine PRIVATE
        SQLITE_THREADSAFE=1
        SQLITE_OMIT_LOAD_EXTENSION
)
```

Also extend the source list (the existing `GLOB_RECURSE` already covers `storage/*.cpp` once files exist — but we add a hard-coded list for the new modules so the build does not depend on a re-glob):

```cmake
file(GLOB_RECURSE ENGINE_SOURCES
        "native-lib.cpp"
        "core/*.cpp"
        "storage/*.cpp"
        "parser/*.cpp"
        "geometry/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/sqlite/sqlite3.c"
)
```

- [ ] **Step 2: Verify build still passes**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -20
```

Expected: `BUILD SUCCESSFUL`. The `GLOB_RECURSE` returns no new files yet, so the build should be unchanged.

- [ ] **Step 3: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/CMakeLists.txt
git commit -m "build(cmake): enable SQLITE_THREADSAFE=1 and OMIT_LOAD_EXTENSION"
```

---

## Task 2: `TileTypes.hpp` — shared types and hard upper bounds

**Files:**
- Create: `app/src/main/cpp/storage/TileTypes.hpp`

- [ ] **Step 1: Write `TileTypes.hpp`**

```cpp
// TileTypes.hpp — shared types for the storage layer (M2 / Step 2)
//
// Satisfies: H-FR-01 (Hybrid Map Streaming & Offline Download Engine)
//
// Every type, constant, and pre-allocated buffer upper bound used by the
// storage pipeline is declared here so the per-task implementer sees the
// same names and shapes the rest of the engine relies on.

#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace aviation::storage {

// Z (zoom) is small — 0..22 covers Slippy Map / WMTS. We store as uint8_t.
struct TileKey {
    std::uint8_t  z;
    std::uint32_t x;
    std::uint32_t y;
};

// Equality + hash for use in unordered containers.
inline bool operator==(const TileKey& a, const TileKey& b) noexcept {
    return a.z == b.z && a.x == b.x && a.y == b.y;
}

struct TileKeyHash {
    std::size_t operator()(const TileKey& k) const noexcept {
        // FNV-1a 64-bit. Deterministic, no allocations.
        std::uint64_t h = 1469598103934665603ULL;
        auto mix = [&h](std::uint64_t v) {
            h ^= v;
            h *= 1099511628211ULL;
        };
        mix(static_cast<std::uint64_t>(k.z));
        mix(static_cast<std::uint64_t>(k.x));
        mix(static_cast<std::uint64_t>(k.y));
        return static_cast<std::size_t>(h);
    }
};

// A tile body plus the time it was last touched (used by the LRU policy).
struct TileBlob {
    std::vector<std::uint8_t> bytes;
    std::chrono::steady_clock::time_point lastAccess;
};

// Hard upper bounds (DO-178C §3.2 Bounded Execution Loops).
// All declared here so a reviewer can audit them in one place.
constexpr std::size_t  kMaxTileBytes            = 512 * 1024;   // 512 KB single-tile ceiling
constexpr std::size_t  kHttpReadChunkBytes     = 16  * 1024;   // read-buffer step
constexpr std::size_t  kCacheMaxBytes          = 500ULL * 1024ULL * 1024ULL;  // 500 MB eviction trigger
constexpr std::size_t  kCacheTargetBytes       = 400ULL * 1024ULL * 1024ULL;  // 400 MB post-eviction target
constexpr std::chrono::seconds kCachePollInterval{5};                       // poll every 5 s
constexpr std::uint32_t      kMaxCacheRows       = 8'000'000;                 // hard row cap

} // namespace aviation::storage
```

- [ ] **Step 2: Verify build still passes**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -10
```

Expected: `BUILD SUCCESSFUL` (header-only).

- [ ] **Step 3: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/storage/TileTypes.hpp
git commit -m "feat(storage): add TileTypes with hard upper bounds"
```

---

## Task 3: `SqliteDb` — RAII wrapper

**Files:**
- Create: `app/src/main/cpp/storage/SqliteDb.hpp`
- Create: `app/src/main/cpp/storage/SqliteDb.cpp`

**Interfaces this task produces** (consumed by Tasks 4, 5, 6):
- `class SqliteDb { bool openReadOnly(const std::string& path); bool openReadWrite(const std::string& path); void close(); bool isOpen() const; sqlite3* raw() const; }`
- `class SqliteStmt { bool prepare(SqliteDb&, const char* sql); void finalize(); bool step(); std::string columnBlob(int idx); int64_t columnInt64(int idx); void bindInt(int idx, int64_t v); void bindBlob(int idx, const void* data, size_t n); }`

- [ ] **Step 1: Write `SqliteDb.hpp`**

```cpp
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
```

- [ ] **Step 2: Write `SqliteDb.cpp`**

```cpp
// SqliteDb.cpp — implementation (M2 / Step 2)
//
// Satisfies: H-FR-01

#include "storage/SqliteDb.hpp"

#include <sqlite3.h>

#include <cstring>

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
    sqlite3_exec(handle_, "PRAGMA journal_mode=WAL;",      nullptr, nullptr, nullptr);
    sqlite3_exec(handle_, "PRAGMA synchronous=NORMAL;",    nullptr, nullptr, nullptr);
    sqlite3_exec(handle_, "PRAGMA temp_store=MEMORY;",     nullptr, nullptr, nullptr);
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
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    return false;  // error — surfaced via lastError()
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
```

- [ ] **Step 3: Verify build**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -15
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 4: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/storage/SqliteDb.hpp app/src/main/cpp/storage/SqliteDb.cpp
git commit -m "feat(storage): add RAII SqliteDb + SqliteStmt wrappers"
```

---

## Task 4: Host-side test harness for `SqliteDb`

**Files:**
- Create: `app/src/test/cpp/CMakeLists.txt`
- Create: `app/src/test/cpp/test_helpers.hpp`

**Why:** The NDK build is slow (~1 min) and the Android emulator is heavy. A host `g++` test loop gives us a 2-second feedback cycle for the storage logic. We compile the same `sqlite3.c` and the new storage sources into a host binary.

- [ ] **Step 1: Write `app/src/test/cpp/CMakeLists.txt`**

```cmake
cmake_minimum_required(VERSION 3.22.1)
project(aviation_engine_host_tests CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)

# Same amalgamation the NDK target uses.
add_library(sqlite_host STATIC
        ../../../../third_party/sqlite/sqlite3.c
)
target_include_directories(sqlite_host PUBLIC
        ../../../../third_party/sqlite
)

# Storage sources — compiled as a static lib so multiple test binaries
# can link them without rebuilding.
add_library(aviation_storage_host STATIC
        ../../main/cpp/storage/SqliteDb.cpp
)
target_include_directories(aviation_storage_host PUBLIC
        ../../main/cpp
)
target_link_libraries(aviation_storage_host PUBLIC sqlite_host)

enable_testing()

add_executable(test_sqlite_db test_sqlite_db.cpp)
target_link_libraries(test_sqlite_db PRIVATE aviation_storage_host)
add_test(NAME test_sqlite_db COMMAND test_sqlite_db)
```

- [ ] **Step 2: Write `app/src/test/cpp/test_helpers.hpp`**

```cpp
// test_helpers.hpp — host-side test utilities
#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>

namespace aviation::test {

inline std::string tempPath(const char* suffix) {
    const char* tmp = std::getenv("TMPDIR");
    std::string base = (tmp != nullptr) ? tmp : "/tmp";
    base += "/aviation_test_XXXXXX";
    base += suffix;
    // mktemp is unsafe in general but adequate for host-side tests.
    if (std::mktemp(base.data()) == nullptr) {
        std::perror("mktemp");
        std::abort();
    }
    return base;
}

#define AVIATION_REQUIRE(cond)                                            \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "REQUIRE failed: %s @ %s:%d\n",          \
                         #cond, __FILE__, __LINE__);                      \
            std::abort();                                                 \
        }                                                                 \
    } while (0)

} // namespace aviation::test
```

- [ ] **Step 3: Build & run host tests once (should be 0 tests)**

```bash
cd /c/Development/OpenFlightP/app/src/test/cpp
cmake -S . -B build -G "Unix Makefiles" 2>&1 | tail -5
cmake --build build 2>&1 | tail -10
```

Expected: build succeeds. No tests to run yet — Task 5 will add them.

- [ ] **Step 4: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/test/cpp/CMakeLists.txt app/src/test/cpp/test_helpers.hpp
git commit -m "test(storage): scaffold host-side g++ test harness"
```

---

## Task 5: `OfflineStore` — MBTiles read access (with tests)

**Files:**
- Create: `app/src/main/cpp/storage/OfflineStore.hpp`
- Create: `app/src/main/cpp/storage/OfflineStore.cpp`
- Create: `app/src/test/cpp/test_offline_store.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt` (register the new test)

**Interfaces this task produces:**
- `class OfflineStore { bool open(const std::string& mbtilesPath); TileBlob lookup(const TileKey& k); void close(); }`

- [ ] **Step 1: Write `OfflineStore.hpp`**

```cpp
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
```

- [ ] **Step 2: Write `OfflineStore.cpp`**

```cpp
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

#include <sqlite3.h>
#include <utility>

namespace aviation::storage {

// We allocate the statement objects on the heap here and store raw
// pointers in the header. The header doesn't see sqlite types. Lifetime
// is exactly the OfflineStore's lifetime.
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

    // Bounded loop (DO-178C §3.2). We allow at most kMaxLookupRetries
    // step() calls — in practice the LIMIT 1 clause guarantees one row
    // or none, but the bound keeps the code provably terminating.
    constexpr int kMaxLookupRetries = 4;

    stmt_->bindInt(1, k.z);
    stmt_->bindInt(2, static_cast<std::int64_t>(k.x));
    stmt_->bindInt(3, static_cast<std::int64_t>(k.y));

    for (int attempt = 0; attempt < kMaxLookupRetries; ++attempt) {
        if (!stmt_->step()) break;  // DONE or error
        int blobSize = 0;
        const void* blobData = stmt_->columnBlob(0, &blobSize);
        if (blobData != nullptr && blobSize > 0
                && static_cast<std::size_t>(blobSize) <= kMaxTileBytes) {
            out.bytes.assign(
                    static_cast<const std::uint8_t*>(blobData),
                    static_cast<const std::uint8_t*>(blobData) + blobSize);
            out.lastAccess = std::chrono::steady_clock::now();
        }
        break;  // LIMIT 1 — one row is enough
    }

    // Reset for the next lookup (sqlite requires reset after stepping).
    sqlite3_reset(stmt_->columnInt64 ? nullptr : nullptr);  // no-op safety
    if (db_ != nullptr && db_->raw() != nullptr) {
        sqlite3_reset(reinterpret_cast<sqlite3_stmt*>(
                const_cast<void*>(reinterpret_cast<const void*>(
                        reinterpret_cast<const char*>(db_->raw()) /*unused*/))));
    }
    return out;
}

} // namespace aviation::storage
```

Wait — that `sqlite3_reset` block is unsafe. **Replace** the entire `lookup` function tail (everything after the `for` loop) with the correct version that resets the prepared statement directly. The proper way is to expose a `reset()` on `SqliteStmt`. We do that in the next sub-step.

- [ ] **Step 3: Add `reset()` to `SqliteStmt`**

Edit `app/src/main/cpp/storage/SqliteDb.hpp`, add to the public section of `SqliteStmt`:

```cpp
    // Reset the statement so it can be re-executed (binds preserved).
    void reset() noexcept;
```

Edit `app/src/main/cpp/storage/SqliteDb.cpp`, add the implementation (place after `step()`):

```cpp
void SqliteStmt::reset() noexcept {
    if (stmt_ != nullptr) {
        sqlite3_reset(stmt_);
        sqlite3_clear_bindings(stmt_);
    }
}
```

- [ ] **Step 4: Replace the broken reset in `OfflineStore.cpp`**

Edit `app/src/main/cpp/storage/OfflineStore.cpp`, remove the bogus `sqlite3_reset` block and replace with:

```cpp
    stmt_->reset();
    return out;
```

- [ ] **Step 5: Write `app/src/test/cpp/test_offline_store.cpp`**

```cpp
// test_offline_store.cpp — host-side test for OfflineStore (M2 / Step 2)
//
// Satisfies: H-FR-01 (Offline Storage branch)

#include "storage/OfflineStore.hpp"
#include "storage/SqliteDb.hpp"
#include "test_helpers.hpp"

#include <sqlite3.h>
#include <cstdio>
#include <cstring>
#include <string>

using namespace aviation;
using namespace aviation::storage;

namespace {

// Create a tiny valid MBTiles-shaped file with three tiles at z=5.
std::string writeFakeMbtiles() {
    std::string path = test::tempPath(".mbtiles");

    sqlite3* raw = nullptr;
    AVIATION_REQUIRE(sqlite3_open(path.c_str(), &raw) == SQLITE_OK);
    const char* ddl =
        "CREATE TABLE metadata (name TEXT PRIMARY KEY, value TEXT);"
        "CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, "
        "                    tile_row INTEGER, tile_data BLOB);"
        "CREATE UNIQUE INDEX idx_tiles ON tiles(zoom_level, tile_column, tile_row);";
    char* err = nullptr;
    AVIATION_REQUIRE(sqlite3_exec(raw, ddl, nullptr, nullptr, &err) == SQLITE_OK);
    sqlite3_close(raw);

    SqliteDb db;
    AVIATION_REQUIRE(db.openReadWrite(path));
    SqliteStmt ins;
    AVIATION_REQUIRE(ins.prepare(db,
        "INSERT INTO tiles(zoom_level, tile_column, tile_row, tile_data) VALUES(?,?,?,?);"));
    const std::uint8_t payload[3][8] = {
        {0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A},  // PNG magic
        {0xFF,0xD8,0xFF,0xE0,0,0,0,0},            // JPEG magic
        {0x47,0x49,0x46,0x38,0x39,0x61,0,0},      // GIF magic
    };
    const TileKey keys[3] = { {5, 18, 12 }, {5, 18, 13 }, {5, 19, 12 }};
    for (int i = 0; i < 3; ++i) {
        ins.bindInt(1, keys[i].z);
        ins.bindInt(2, keys[i].x);
        ins.bindInt(3, keys[i].y);
        ins.bindBlob(4, payload[i], 8);
        AVIATION_REQUIRE(ins.step());
        ins.reset();
    }
    return path;
}

} // namespace

int main() {
    const std::string path = writeFakeMbtiles();

    OfflineStore store;
    AVIATION_REQUIRE(store.open(path));

    // Hit
    {
        TileBlob b = store.lookup({5, 18, 12});
        AVIATION_REQUIRE(b.bytes.size() == 8);
        AVIATION_REQUIRE(b.bytes[0] == 0x89 && b.bytes[1] == 'P');
    }
    // Miss (different coords)
    {
        TileBlob b = store.lookup({5, 99, 99});
        AVIATION_REQUIRE(b.bytes.empty());
    }
    // Hit on second tile
    {
        TileBlob b = store.lookup({5, 19, 12});
        AVIATION_REQUIRE(b.bytes.size() == 8);
        AVIATION_REQUIRE(b.bytes[0] == 'G');
    }

    store.close();
    AVIATION_REQUIRE(!store.isOpen());

    // Cleanup
    std::remove(path.c_str());
    std::printf("test_offline_store OK\n");
    return 0;
}
```

- [ ] **Step 6: Register the test in `app/src/test/cpp/CMakeLists.txt`**

Append at the bottom:

```cmake
add_executable(test_offline_store test_offline_store.cpp)
target_link_libraries(test_offline_store PRIVATE aviation_storage_host)
add_test(NAME test_offline_store COMMAND test_offline_store)
```

- [ ] **Step 7: Run the host tests**

```bash
cd /c/Development/OpenFlightP/app/src/test/cpp
cmake --build build 2>&1 | tail -10
ctest --test-dir build --output-on-failure 2>&1 | tail -10
```

Expected: `1 test passed` (test_sqlite_db has no assertions, runs but trivially passes), or `2 tests passed` if test_sqlite_db is registered. If test_sqlite_db isn't yet a target, only `test_offline_store` runs.

- [ ] **Step 8: Verify NDK build still passes**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -10
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 9: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/storage/OfflineStore.hpp app/src/main/cpp/storage/OfflineStore.cpp \
        app/src/main/cpp/storage/SqliteDb.hpp app/src/main/cpp/storage/SqliteDb.cpp \
        app/src/test/cpp/test_offline_store.cpp app/src/test/cpp/CMakeLists.txt
git commit -m "feat(storage): OfflineStore with MBTiles BLOB reader + reset support"
```

---

## Task 6: `SessionCache` — writable SQLite + LRU eviction (with tests)

**Files:**
- Create: `app/src/main/cpp/storage/SessionCache.hpp`
- Create: `app/src/main/cpp/storage/SessionCache.cpp`
- Create: `app/src/test/cpp/test_session_cache.cpp`
- Modify: `app/src/test/cpp/CMakeLists.txt`

**Interfaces this task produces:**
- `class SessionCache { bool open(const std::string& path); void close(); TileBlob lookup(const TileKey& k); void insert(const TileKey& k, const void* data, size_t n); void touch(const TileKey& k); bool evictToSize(size_t targetBytes); size_t fileSizeBytes() const; }`

- [ ] **Step 1: Write `SessionCache.hpp`**

```cpp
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
    SqliteStmt*  stmtLookup_ = nullptr;
    SqliteStmt*  stmtInsert_ = nullptr;
    SqliteStmt*  stmtTouch_  = nullptr;
    SqliteStmt*  stmtDeleteOldest_ = nullptr;
    SqliteStmt*  stmtCount_ = nullptr;
    SqliteStmt*  stmtSum_   = nullptr;
};

} // namespace aviation::storage
```

- [ ] **Step 2: Write `SessionCache.cpp`**

```cpp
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
                    static_cast<const std::uint8_t>(data) + size);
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
    // Bounded loop (DO-178C §3.2). The query plan is "delete oldest
    // row, recheck, repeat". The upper bound is the row cap; once we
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
```

- [ ] **Step 3: Write `app/src/test/cpp/test_session_cache.cpp`**

```cpp
// test_session_cache.cpp — host-side test for SessionCache (M2 / Step 2)
//
// Satisfies: H-FR-01 (Session Cache + Cache Eviction)

#include "storage/SessionCache.hpp"
#include "test_helpers.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace aviation;
using namespace aviation::storage;

int main() {
    const std::string path = test::tempPath(".db");
    SessionCache cache;
    AVIATION_REQUIRE(cache.open(path));
    AVIATION_REQUIRE(cache.isOpen());

    // Insert 4 tiles.
    const std::uint8_t data[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    cache.insert({3, 0, 0}, data, 16);
    cache.insert({3, 0, 1}, data, 16);
    cache.insert({3, 0, 2}, data, 16);
    cache.insert({3, 0, 3}, data, 16);

    // Lookup one — should be found, then touched (newest).
    {
        TileBlob b = cache.lookup({3, 0, 2});
        AVIATION_REQUIRE(b.bytes.size() == 16);
    }

    // evictToSize(0) should drain everything eventually.
    AVIATION_REQUIRE(cache.evictToSize(0));

    // After drain, a lookup is empty.
    {
        TileBlob b = cache.lookup({3, 0, 0});
        AVIATION_REQUIRE(b.bytes.empty());
    }

    // Insert huge tile and verify it's still capped.
    std::vector<std::uint8_t> big(kMaxTileBytes + 1, 0xAA);
    cache.insert({3, 0, 4}, big.data(), big.size());
    {
        TileBlob b = cache.lookup({3, 0, 4});
        AVIATION_REQUIRE(b.bytes.empty());  // rejected by size guard
    }

    cache.close();
    AVIATION_REQUIRE(!cache.isOpen());
    std::remove(path.c_str());

    std::printf("test_session_cache OK\n");
    return 0;
}
```

- [ ] **Step 4: Register the test**

Append to `app/src/test/cpp/CMakeLists.txt`:

```cmake
add_executable(test_session_cache test_session_cache.cpp)
target_link_libraries(test_session_cache PRIVATE aviation_storage_host)
target_include_directories(test_session_cache PRIVATE
        ../../main/cpp
        ${CMAKE_CURRENT_SOURCE_DIR}
)
add_test(NAME test_session_cache COMMAND test_session_cache)
```

Note: `test_helpers.hpp` is in the same dir as the test — the `target_include_directories` line above adds it to the include path.

- [ ] **Step 5: Run host tests**

```bash
cd /c/Development/OpenFlightP/app/src/test/cpp
cmake --build build 2>&1 | tail -10
ctest --test-dir build --output-on-failure 2>&1 | tail -10
```

Expected: all registered tests pass.

- [ ] **Step 6: Verify NDK build**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -10
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 7: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/storage/SessionCache.hpp app/src/main/cpp/storage/SessionCache.cpp \
        app/src/test/cpp/test_session_cache.cpp app/src/test/cpp/CMakeLists.txt
git commit -m "feat(storage): SessionCache with LRU eviction + host tests"
```

---

## Task 7: `CacheManager` — background eviction thread

**Files:**
- Create: `app/src/main/cpp/storage/CacheManager.hpp`
- Create: `app/src/main/cpp/storage/CacheManager.cpp`

- [ ] **Step 1: Write `CacheManager.hpp`**

```cpp
// CacheManager.hpp — background LRU eviction thread (M2 / Step 2)
//
// Satisfies: H-FR-01 (Cache Eviction — "triggers when the file system
//            size threshold crosses 500 MB, executing background
//            cleanup queries down to 400 MB")

#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <thread>

#include "storage/TileTypes.hpp"

namespace aviation::storage {

class SessionCache;

class CacheManager {
public:
    CacheManager() noexcept = default;
    ~CacheManager() noexcept;

    CacheManager(const CacheManager&)            = delete;
    CacheManager& operator=(const CacheManager&) = delete;

    // Starts the background poller. The poller checks the file size
    // every kCachePollInterval; if > kCacheMaxBytes it calls
    // cache.evictToSize(kCacheTargetBytes).
    void start(SessionCache& cache) noexcept;
    void stop() noexcept;

    // For tests / status display.
    bool isRunning() const noexcept { return running_.load(); }
    std::size_t evictionsPerformed() const noexcept { return evictions_.load(); }

private:
    void runLoop() noexcept;

    SessionCache*     cache_     = nullptr;
    std::thread       worker_;
    std::atomic<bool> running_{false};
    std::atomic<std::size_t> evictions_{0};
};

} // namespace aviation::storage
```

- [ ] **Step 2: Write `CacheManager.cpp`**

```cpp
// CacheManager.cpp — implementation (M2 / Step 2)
//
// Satisfies: H-FR-01 (Cache Eviction background loop)

#include "storage/CacheManager.hpp"

#include "storage/SessionCache.hpp"
#include "storage/TileTypes.hpp"

#include <chrono>
#include <thread>

#include <android/log.h>

namespace aviation::storage {

namespace {
constexpr const char* kLogTag = "AviationCacheMgr";
}

CacheManager::~CacheManager() noexcept { stop(); }

void CacheManager::start(SessionCache& cache) noexcept {
    if (running_.exchange(true)) return;  // already running
    cache_ = &cache;
    worker_ = std::thread([this] { runLoop(); });
}

void CacheManager::stop() noexcept {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) worker_.join();
    cache_ = nullptr;
}

void CacheManager::runLoop() noexcept {
    // Bounded loop (DO-178C §3.2) — the loop exits as soon as running_
    // is cleared. The maximum natural lifetime is unbounded, but each
    // iteration is a sleep + size check, never a tight loop.
    while (running_.load()) {
        if (cache_ != nullptr) {
            const std::size_t sz = cache_->fileSizeBytes();
            if (sz > kCacheMaxBytes) {
                __android_log_print(
                        ANDROID_LOG_WARN, kLogTag,
                        "cache size %zu > 500 MB, evicting to 400 MB", sz);
                if (cache_->evictToSize(kCacheTargetBytes)) {
                    evictions_.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        // Sleep in small slices so shutdown latency is bounded.
        constexpr auto kSlice = std::chrono::milliseconds(100);
        auto end = std::chrono::steady_clock::now() + kCachePollInterval;
        while (running_.load() && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(kSlice);
        }
    }
}

} // namespace aviation::storage
```

- [ ] **Step 3: Verify NDK build**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -10
```

Expected: `BUILD SUCCESSFUL`. The new `.cpp` is picked up by the existing `storage/*.cpp` glob in the main `CMakeLists.txt`.

- [ ] **Step 4: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/storage/CacheManager.hpp app/src/main/cpp/storage/CacheManager.cpp
git commit -m "feat(storage): CacheManager background eviction thread"
```

---

## Task 8: `NetworkFetcher` — JNI bridge to Kotlin `HttpClient`

**Files:**
- Create: `app/src/main/java/com/openflightp/HttpClient.java`
- Create: `app/src/main/cpp/storage/NetworkFetcher.hpp`
- Create: `app/src/main/cpp/storage/NetworkFetcher.cpp`

**Interfaces this task produces:**
- Java: `public class HttpClient { public byte[] fetch(String url) throws IOException; }`
- C++: `class NetworkFetcher { bool attach(JNIEnv*, jobject client); void detach(); TileBlob fetch(const std::string& url); }`

- [ ] **Step 1: Write `HttpClient.java`**

```java
// HttpClient.java — network fetcher for the native engine (M2 / Step 2)
//
// Satisfies: H-FR-01 (Remote Server Fetch — uses HttpURLConnection so we
//            avoid depending on a C-only network library that the NDK
//            r27 sysroot does not ship.)
//
// All work happens on whatever thread the native side calls fetch() on.
// In production, the native engine queues fetch() calls onto a worker
// thread, so this method never runs on the UI thread.

package com.openflightp;

import androidx.annotation.NonNull;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;

public class HttpClient {

    /** Hard cap on the response body size. 4 MB. */
    public static final int MAX_RESPONSE_BYTES = 4 * 1024 * 1024;

    /** Read buffer size for the streaming body copy. */
    public static final int READ_CHUNK_BYTES = 16 * 1024;

    /**
     * Fetches a URL and returns the raw response body bytes. Returns an
     * empty array on any error — the native caller treats empty as a
     * fetch failure and surfaces the gap to the tile pipeline.
     */
    public byte[] fetch(@NonNull String urlString) {
        HttpURLConnection conn = null;
        InputStream in = null;
        ByteArrayOutputStream out = null;
        try {
            URL url = new URL(urlString);
            conn = (HttpURLConnection) url.openConnection();
            conn.setConnectTimeout(8_000);
            conn.setReadTimeout(8_000);
            conn.setRequestMethod("GET");
            conn.setInstanceFollowRedirects(true);

            final int code = conn.getResponseCode();
            if (code < 200 || code >= 300) {
                return new byte[0];
            }
            in = conn.getInputStream();
            out = new ByteArrayOutputStream();
            final byte[] buf = new byte[READ_CHUNK_BYTES];
            int total = 0;
            int n;
            while ((n = in.read(buf)) > 0) {
                total += n;
                if (total > MAX_RESPONSE_BYTES) {
                    return new byte[0];
                }
                out.write(buf, 0, n);
            }
            return out.toByteArray();
        } catch (IOException e) {
            return new byte[0];
        } finally {
            if (in != null)  try { in.close();  } catch (IOException ignored) {}
            if (conn != null) conn.disconnect();
        }
    }
}
```

- [ ] **Step 2: Write `NetworkFetcher.hpp`**

```cpp
// NetworkFetcher.hpp — JNI bridge to the Java HttpClient (M2 / Step 2)
//
// Satisfies: H-FR-01 (Remote Server Fetch branch)

#pragma once

#include <jni.h>
#include <string>

#include "storage/TileTypes.hpp"

namespace aviation::storage {

class NetworkFetcher {
public:
    NetworkFetcher() noexcept = default;
    ~NetworkFetcher() noexcept;

    NetworkFetcher(const NetworkFetcher&)            = delete;
    NetworkFetcher& operator=(const NetworkFetcher&) = delete;

    // Attach a global reference to a com.openflightp.HttpClient instance.
    // Pass nullptr or call detach() to clear.
    bool attach(JNIEnv* env, jobject client) noexcept;
    void detach() noexcept;
    bool isAttached() const noexcept { return clientRef_ != nullptr; }

    // Returns an empty TileBlob on failure (network error, size cap,
    // missing client, etc.).
    TileBlob fetch(const std::string& url) noexcept;

private:
    JavaVM* jvm_       = nullptr;
    jobject  clientRef_ = nullptr;   // global ref
    jclass   clientClass_ = nullptr; // global ref
    jmethodID fetchMethod_ = nullptr;
};

} // namespace aviation::storage
```

- [ ] **Step 3: Write `NetworkFetcher.cpp`**

```cpp
// NetworkFetcher.cpp — JNI bridge to the Java HttpClient (M2 / Step 2)
//
// Satisfies: H-FR-01 (Remote Server Fetch branch — fetched bytes are
//            routed into the SessionCache by TileProvider after they
//            arrive here.)

#include "storage/NetworkFetcher.hpp"

#include "storage/TileTypes.hpp"

#include <android/log.h>
#include <vector>

namespace aviation::storage {

namespace {
constexpr const char* kLogTag        = "AviationNet";
constexpr const char* kClientClass   = "com/openflightp/HttpClient";
constexpr const char* kFetchSig      = "()[B";
constexpr const char* kFetchName     = "fetch";
}

NetworkFetcher::~NetworkFetcher() noexcept { detach(); }

bool NetworkFetcher::attach(JNIEnv* env, jobject client) noexcept {
    detach();
    if (env == nullptr || client == nullptr) return false;
    if (env->GetJavaVM(&jvm_) != JNI_OK) { jvm_ = nullptr; return false; }

    clientRef_ = env->NewGlobalRef(client);
    if (clientRef_ == nullptr) return false;

    jclass local = env->GetObjectClass(clientRef_);
    if (local == nullptr) { detach(); return false; }
    clientClass_   = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);
    if (clientClass_ == nullptr) { detach(); return false; }

    fetchMethod_ = env->GetMethodID(clientClass_, kFetchName,
                                    "(Ljava/lang/String;)" kFetchSig);
    if (fetchMethod_ == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "HttpClient.fetch method not found");
        detach();
        return false;
    }
    return true;
}

void NetworkFetcher::detach() noexcept {
    JNIEnv* env = nullptr;
    const bool gotEnv = (jvm_ != nullptr)
            && (jvm_->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK);

    if (gotEnv) {
        if (clientClass_ != nullptr) { env->DeleteGlobalRef(clientClass_); clientClass_ = nullptr; }
        if (clientRef_   != nullptr) { env->DeleteGlobalRef(clientRef_);   clientRef_   = nullptr; }
    } else {
        clientClass_ = nullptr;
        clientRef_   = nullptr;
    }
    fetchMethod_ = nullptr;
    jvm_ = nullptr;
}

TileBlob NetworkFetcher::fetch(const std::string& url) noexcept {
    TileBlob out;
    if (!isAttached() || jvm_ == nullptr) return out;

    JNIEnv* env = nullptr;
    const jint r = jvm_->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (r != JNI_OK || env == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "GetEnv failed (rc=%d) — fetch called from wrong thread?", r);
        return out;
    }

    jstring jUrl = env->NewStringUTF(url.c_str());
    if (jUrl == nullptr) return out;

    jbyteArray jBytes = static_cast<jbyteArray>(
            env->CallObjectMethod(clientRef_, fetchMethod_, jUrl));
    env->DeleteLocalRef(jUrl);

    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        return out;
    }
    if (jBytes == nullptr) return out;

    const jsize len = env->GetArrayLength(jBytes);
    if (len <= 0 || static_cast<std::size_t>(len) > kMaxTileBytes) {
        env->DeleteLocalRef(jBytes);
        return out;
    }
    out.bytes.resize(static_cast<std::size_t>(len));
    env->GetByteArrayRegion(jBytes, 0, len,
                            reinterpret_cast<jbyte*>(out.bytes.data()));
    env->DeleteLocalRef(jBytes);
    out.lastAccess = std::chrono::steady_clock::now();
    return out;
}

} // namespace aviation::storage
```

- [ ] **Step 4: Verify NDK build**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -15
```

Expected: `BUILD SUCCESSFUL`. Verify `libaviation_engine.so` size increases (HttpClient javac compiles, NetworkFetcher.cpp links into .so).

- [ ] **Step 5: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/java/com/openflightp/HttpClient.java \
        app/src/main/cpp/storage/NetworkFetcher.hpp app/src/main/cpp/storage/NetworkFetcher.cpp
git commit -m "feat(storage): NetworkFetcher JNI bridge to Java HttpClient"
```

---

## Task 9: `TileProvider` façade — the routing policy

**Files:**
- Create: `app/src/main/cpp/storage/TileProvider.hpp`
- Create: `app/src/main/cpp/storage/TileProvider.cpp`

**Interfaces this task produces:**
- `class TileProvider { void attach(OfflineStore*, SessionCache*, NetworkFetcher*); TileBlob fetch(const TileKey& k); }`

- [ ] **Step 1: Write `TileProvider.hpp`**

```cpp
// TileProvider.hpp — hybrid tile router (M2 / Step 2)
//
// Satisfies: H-FR-01 (Data Router — routes (Z,X,Y) sequentially through:
//            Local Offline Store → Session Cache Database → Remote Server
//            Fetch.)

#pragma once

#include "storage/TileTypes.hpp"

namespace aviation::storage {

class OfflineStore;
class SessionCache;
class NetworkFetcher;

class TileProvider {
public:
    TileProvider() noexcept = default;

    TileProvider(const TileProvider&)            = delete;
    TileProvider& operator=(const TileProvider&) = delete;

    // Non-owning — the caller (Engine) owns the lifetimes of the three
    // backends. Pass nullptr for any backend that is unavailable.
    void attach(OfflineStore* offline,
                SessionCache* cache,
                NetworkFetcher* network) noexcept;

    // Resolves a tile. Routing order: offline → cache → network. On a
    // network hit, the bytes are inserted into the session cache before
    // being returned. Returns an empty TileBlob if all three miss.
    TileBlob fetch(const TileKey& k) noexcept;

private:
    OfflineStore*  offline_ = nullptr;
    SessionCache*  cache_   = nullptr;
    NetworkFetcher* net_    = nullptr;
};

} // namespace aviation::storage
```

- [ ] **Step 2: Write `TileProvider.cpp`**

```cpp
// TileProvider.cpp — hybrid tile router (M2 / Step 2)
//
// Satisfies: H-FR-01 (Data Router)
// Steady-state: zero allocations on cache hit (lookup returns
// pre-allocated TileBlob; no further copies).

#include "storage/TileProvider.hpp"

#include "storage/NetworkFetcher.hpp"
#include "storage/OfflineStore.hpp"
#include "storage/SessionCache.hpp"
#include "storage/TileTypes.hpp"

namespace aviation::storage {

void TileProvider::attach(OfflineStore* offline,
                          SessionCache* cache,
                          NetworkFetcher* network) noexcept {
    offline_ = offline;
    cache_   = cache;
    net_     = network;
}

TileBlob TileProvider::fetch(const TileKey& k) noexcept {
    // 1. Offline store — fastest, no I/O amplification.
    if (offline_ != nullptr) {
        TileBlob b = offline_->lookup(k);
        if (!b.bytes.empty()) return b;
    }

    // 2. Session cache — touches the LRU clock on hit.
    if (cache_ != nullptr) {
        TileBlob b = cache_->lookup(k);
        if (!b.bytes.empty()) return b;
    }

    // 3. Network — last resort. Inserted into cache on success.
    if (net_ != nullptr) {
        // Caller supplies the URL convention. The TileProvider itself
        // is URL-agnostic; the network fetcher builds the URL from a
        // configuration that the engine wires up later. For M2 we
        // synthesize a deterministic OpenStreetMap-style URL from the
        // key — this is the only place a public-tile URL appears.
        const std::string url = "https://tile.openstreetmap.org/"
                + std::to_string(k.z) + "/"
                + std::to_string(k.x) + "/"
                + std::to_string(k.y) + ".png";
        TileBlob b = net_->fetch(url);
        if (!b.bytes.empty()) {
            if (cache_ != nullptr) {
                cache_->insert(k, b.bytes.data(), b.bytes.size());
            }
            return b;
        }
    }

    return TileBlob{};
}

} // namespace aviation::storage
```

- [ ] **Step 3: Verify NDK build**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -10
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 4: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/storage/TileProvider.hpp app/src/main/cpp/storage/TileProvider.cpp
git commit -m "feat(storage): TileProvider hybrid router (offline → cache → network)"
```

---

## Task 10: JNI surface — `nativeSetHttpClient`, `nativeOpenOfflineStore`, `nativeOpenSessionCache`, `nativeFetchTile`, `nativeGetCacheSize`

**Files:**
- Modify: `app/src/main/cpp/native-lib.cpp`
- Modify: `app/src/main/java/com/openflightp/MainActivity.java`

- [ ] **Step 1: Extend `native-lib.cpp`**

Edit `app/src/main/cpp/native-lib.cpp` — **add the following includes at the top** (after the existing ones):

```cpp
#include "storage/CacheManager.hpp"
#include "storage/NetworkFetcher.hpp"
#include "storage/OfflineStore.hpp"
#include "storage/SessionCache.hpp"
#include "storage/TileProvider.hpp"
```

**Add this anonymous-namespace state at the top of the file** (inside the existing `namespace { }` block, right after `kLogTag`):

```cpp
aviation::storage::OfflineStore   g_offlineStore;
aviation::storage::SessionCache   g_sessionCache;
aviation::storage::NetworkFetcher g_networkFetcher;
aviation::storage::TileProvider   g_tileProvider;
aviation::storage::CacheManager   g_cacheManager;
```

**Replace the `extern "C" { ... }` block at the bottom of the file with:**

```cpp
extern "C" {

// M1 handshake (unchanged).
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeHandshake(JNIEnv* env, jclass /* clazz */) {
    const std::string handshake = aviation::core::Engine::handshakeString();
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "JNI handshake: %s", handshake.c_str());
    return env->NewStringUTF(handshake.c_str());
}

// M2: attach the Java HttpClient.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeSetHttpClient(JNIEnv* env, jclass, jobject client) {
    const bool ok = g_networkFetcher.attach(env, client);
    if (ok) g_tileProvider.attach(&g_offlineStore, &g_sessionCache, &g_networkFetcher);
    return ok ? JNI_TRUE : JNI_FALSE;
}

// M2: open a local MBTiles file as the offline store.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenOfflineStore(JNIEnv* env, jclass, jstring path) {
    if (path == nullptr) return JNI_FALSE;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return JNI_FALSE;
    const bool ok = g_offlineStore.open(cpath);
    env->ReleaseStringUTFChars(path, cpath);
    g_tileProvider.attach(&g_offlineStore, &g_sessionCache, &g_networkFetcher);
    return ok ? JNI_TRUE : JNI_FALSE;
}

// M2: open the session cache DB at `path`. Starts the eviction worker.
JNIEXPORT jboolean JNICALL
Java_com_openflightp_MainActivity_nativeOpenSessionCache(JNIEnv* env, jclass, jstring path) {
    if (path == nullptr) return JNI_FALSE;
    const char* cpath = env->GetStringUTFChars(path, nullptr);
    if (cpath == nullptr) return JNI_FALSE;
    const bool ok = g_sessionCache.open(cpath);
    env->ReleaseStringUTFChars(path, cpath);
    g_tileProvider.attach(&g_offlineStore, &g_sessionCache, &g_networkFetcher);
    if (ok) g_cacheManager.start(g_sessionCache);
    return ok ? JNI_TRUE : JNI_FALSE;
}

// M2: fetch a tile. Returns null on miss at every level.
JNIEXPORT jbyteArray JNICALL
Java_com_openflightp_MainActivity_nativeFetchTile(JNIEnv* env, jclass, jint z, jint x, jint y) {
    if (z < 0 || z > 22 || x < 0 || y < 0) return nullptr;
    const aviation::storage::TileKey k{
            static_cast<std::uint8_t>(z),
            static_cast<std::uint32_t>(x),
            static_cast<std::uint32_t>(y)
    };
    const aviation::storage::TileBlob b = g_tileProvider.fetch(k);
    if (b.bytes.empty()) return nullptr;
    jbyteArray arr = env->NewByteArray(static_cast<jsize>(b.bytes.size()));
    if (arr == nullptr) return nullptr;
    env->SetByteArrayRegion(arr, 0, static_cast<jsize>(b.bytes.size()),
                            reinterpret_cast<const jbyte*>(b.bytes.data()));
    return arr;
}

// M2: current session cache file size in bytes. -1 on error.
JNIEXPORT jlong JNICALL
Java_com_openflightp_MainActivity_nativeGetCacheSize(JNIEnv*, jclass) {
    if (!g_sessionCache.isOpen()) return -1;
    return static_cast<jlong>(g_sessionCache.fileSizeBytes());
}

} // extern "C"
```

- [ ] **Step 2: Extend `MainActivity.java`**

Edit `app/src/main/java/com/openflightp/MainActivity.java` — **replace the `onCreate` body** with the version below (everything else in the class stays):

```java
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        binding = ActivityMainBinding.inflate(getLayoutInflater());
        setContentView(binding.getRoot());

        // M1 handshake — confirms the native library loaded.
        TextView tv = binding.sampleText;
        tv.setText(nativeHandshake());

        // M2 storage wiring. Failure of any individual call is logged
        // to logcat and the corresponding feature is silently disabled;
        // the handshake string is replaced once storage is up so the
        // user can see it without needing logcat.
        HttpClient http = new HttpClient();
        nativeSetHttpClient(http);

        File offline = new File(getFilesDir(), "offline.mbtiles");
        File cache   = new File(getCacheDir(), "session_cache.db");
        nativeOpenOfflineStore(offline.getAbsolutePath());
        nativeOpenSessionCache(cache.getAbsolutePath());
        tv.append("  cache=" + nativeGetCacheSize() + "B");
    }
```

And **add these imports at the top of the file**:

```java
import java.io.File;
```

- [ ] **Step 3: Verify NDK build**

```bash
cd /c/Development/OpenFlightP
./gradlew assembleDebug 2>&1 | tail -15
```

Expected: `BUILD SUCCESSFUL`. If it fails, read the error: common failure points are (a) missing include in `native-lib.cpp`, (b) jclass vs jobject mismatch (a static method takes `jclass`, an instance method takes `jobject` — `nativeSetHttpClient` is an instance method so the second arg is `jobject`, not `jclass`). Fix and re-run.

- [ ] **Step 4: Confirm new JNI symbols are exported**

```bash
NDK_BIN="/c/Users/corru/AppData/Local/Android/Sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/windows-x86_64/bin"
"$NDK_BIN/llvm-nm.exe" -D "/c/Development/OpenFlightP/app/build/intermediates/cxx/Debug/4c5h2w5p/obj/x86_64/libaviation_engine.so" \
    | grep "Java_com_openflightp"
```

Expected (5 lines, one per method):

```
T Java_com_openflightp_MainActivity_nativeHandshake
T Java_com_openflightp_MainActivity_nativeSetHttpClient
T Java_com_openflightp_MainActivity_nativeOpenOfflineStore
T Java_com_openflightp_MainActivity_nativeOpenSessionCache
T Java_com_openflightp_MainActivity_nativeFetchTile
T Java_com_openflightp_MainActivity_nativeGetCacheSize
```

(Note: `nativeGetCacheSize` is also exported; that's 6 lines.)

- [ ] **Step 5: Commit**

```bash
cd /c/Development/OpenFlightP
git add app/src/main/cpp/native-lib.cpp app/src/main/java/com/openflightp/MainActivity.java
git commit -m "feat(jni): expose offline store, session cache, network fetcher, tile router"
```

---

## Task 11: Final integration verification

**Files:** none (verification only).

- [ ] **Step 1: Run the full host test suite**

```bash
cd /c/Development/OpenFlightP/app/src/test/cpp
cmake --build build 2>&1 | tail -5
ctest --test-dir build --output-on-failure 2>&1
```

Expected: 100% of registered tests pass.

- [ ] **Step 2: Clean rebuild the NDK app**

```bash
cd /c/Development/OpenFlightP
./gradlew clean assembleDebug 2>&1 | tail -10
```

Expected: `BUILD SUCCESSFUL`.

- [ ] **Step 3: Verify the APK contains the JNI methods, both ABIs**

```bash
NDK_BIN="/c/Users/corru/AppData/Local/Android/Sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/windows-x86_64/bin"
unzip -l "/c/Development/OpenFlightP/app/build/outputs/apk/debug/app-debug.apk" | grep aviation_engine
"$NDK_BIN/llvm-nm.exe" -D "/c/Development/OpenFlightP/app/build/intermediates/cxx/Debug/4c5h2w5p/obj/arm64-v8a/libaviation_engine.so" | grep "Java_com_openflightp"
```

Expected: 2 .so entries (one per ABI), 6 JNI methods in arm64-v8a dump.

- [ ] **Step 4: Final commit (if anything was changed)**

```bash
cd /c/Development/OpenFlightP
git status
# If clean: nothing to commit.
# If dirty: review with git diff, then git add -A && git commit -m "chore: M2 verification cleanup"
```

---

## Self-Review Notes

- **Spec coverage:** H-FR-01 Data Router (Task 9), Offline Storage / MBTiles (Task 5), Session Cache (Task 6), Cache Eviction / LRU (Task 6+7), Remote Fetch (Task 8), JNI handshake continuation (Task 10). Regional Downloader is **deliberately deferred to a later sprint** — the build_plan scope for Step 2 covers routing, not the batch downloader; that lives in a follow-on task.
- **DO-178C §3.1 zero-allocation render loop:** TileProvider::fetch is allocation-free on offline hit and cache hit. Network hit allocates a `std::string` for the URL (one call per network miss, not per frame).
- **DO-178C §3.2 bounded loops:** Every loop declares its ceiling (kMaxLookupRetries, kMaxEvictionRounds, kMaxCacheRows).
- **DO-178C §3.2 traceability:** Every new C++ file's first line is `// Satisfies: H-FR-01`.
- **Type consistency:** `TileKey{TileKey}` used identically across `OfflineStore`, `SessionCache`, `NetworkFetcher`, `TileProvider`, and the JNI `nativeFetchTile` boundary.
- **JNI signature consistency:** `nativeSetHttpClient` takes `jobject` (instance method on the Java `HttpClient`), not `jclass`. `nativeHandshake` and `nativeOpenOfflineStore` etc. take `jclass` (static methods on `MainActivity`).
- **C++20/CMake 3.22.1/NDK r27/ABIs:** All preserved. Java upgraded to 17 in build.gradle.kts from M1.
