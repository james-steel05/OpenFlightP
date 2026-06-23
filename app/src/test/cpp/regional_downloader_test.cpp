// regional_downloader_test.cpp — host-side verification of MBTiles schema
// and bounding-box → tile-coord intersection. This test does NOT exercise
// the network path — only the schema and tile-coord math. The JNI surface
// covers the full end-to-end call at the Android app layer.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <unistd.h>   // mktemp on MinGW/POSIX

#include <sqlite3.h>  // sqlite3_exec, SQLITE_OK for the schema DDL path

#include "geometry/WebMercator.hpp"
#include "storage/SqliteDb.hpp"

using aviation::geometry::Mercator;
using aviation::storage::SqliteDb;
using aviation::storage::SqliteStmt;

namespace {

int g_failures = 0;

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

std::string tmpPath() {
    // Use std::filesystem for a portable temp dir (works on MinGW and
    // POSIX; on Windows it returns %TEMP% / $TMP / $USERPROFILE/AppData).
    std::filesystem::path dir;
    try {
        dir = std::filesystem::temp_directory_path();
    } catch (const std::exception&) {
        dir = std::filesystem::current_path();
    }
    // MinGW's mktemp only accepts `XXXXXX` at the END of the path; it
    // returns EINVAL for `XXXXXX.<suffix>`. Keep the template at the
    // very end and append the extension afterwards.
    std::string base = (dir / "regional_test_XXXXXX").string();
    // mktemp (POSIX / MinGW) only accepts '/' separators; replace
    // any Windows backslashes with forward slashes so it accepts the path.
    for (char& c : base) if (c == '\\') c = '/';
    if (mktemp(base.data()) == nullptr) {
        std::perror("mktemp");
        std::abort();
    }
    return base + ".mbtiles";
}

} // namespace

int main() {
    // (1) Bounding-box math: SA frame at z=5..7 is a few tiles per zoom.
    // The exact count depends on where the lat/lon edges land, but it
    // must be small and bounded.
    //
    // Slippy Y grows southward: lat=-22 (north) has y < lat=-35 (south).
    // The number of tiles is (se.y - nw.y + 1) when se.y >= nw.y, else 0.
    for (int z = 5; z <= 7; ++z) {
        const auto nw = Mercator::deg2num(-22.0, 16.0, z);
        const auto se = Mercator::deg2num(-35.0, 33.0, z);
        const auto xCount = (se.first  >= nw.first)  ? (se.first  - nw.first  + 1) : 0u;
        const auto yCount = (se.second >= nw.second) ? (se.second - nw.second + 1) : 0u;
        const auto nTiles = xCount * yCount;
        std::printf("z=%d xCount=%u yCount=%u nTiles=%u\n", z, xCount, yCount, nTiles);
        CHECK(nTiles > 0, "z in [5,7] yields > 0 tiles for SA frame");
        CHECK(nTiles <= 256u, "z in [5,7] yields <= 256 tiles for SA frame");
    }

    // (2) MBTiles schema round-trip — write one tile, read it back.
    const std::string path = tmpPath();
    {
        SqliteDb db;
        CHECK(db.openReadWrite(path), "openReadWrite new mbtiles");

        // Run schema DDL inline (same as RegionalDownloader::MbtilesWriter).
        const char* createTiles =
            "CREATE TABLE tiles ("
            "  zoom_level  INTEGER NOT NULL,"
            "  tile_column INTEGER NOT NULL,"
            "  tile_row    INTEGER NOT NULL,"
            "  tile_data   BLOB    NOT NULL,"
            "  PRIMARY KEY (zoom_level, tile_column, tile_row)"
            ");";
        const char* createMeta =
            "CREATE TABLE metadata (name TEXT NOT NULL PRIMARY KEY, value TEXT NOT NULL);";
        char* errmsg = nullptr;
        CHECK(sqlite3_exec(db.raw(), createTiles, nullptr, nullptr, &errmsg) == SQLITE_OK,
              "CREATE tiles");
        CHECK(sqlite3_exec(db.raw(), createMeta,  nullptr, nullptr, &errmsg) == SQLITE_OK,
              "CREATE metadata");

        // Insert one tile at (z=5, x=18, slippy y=20) — TMS row = 31 - 20 = 11.
        const std::uint64_t tmsRow = (1ULL << 5) - 1ULL - 20ULL;
        SqliteStmt stmt;
        CHECK(stmt.prepare(db,
            "INSERT OR REPLACE INTO tiles "
            "(zoom_level, tile_column, tile_row, tile_data) VALUES (?, ?, ?, ?)"),
            "prepare INSERT");
        stmt.bindInt(1, 5);
        stmt.bindInt(2, 18);
        stmt.bindInt(3, static_cast<std::int64_t>(tmsRow));
        const std::uint8_t blob[6] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A};
        stmt.bindBlob(4, blob, sizeof(blob));
        stmt.step();
        stmt.reset();
    }

    // (3) Read it back and confirm the TMS-flipped row.
    {
        SqliteDb db;
        CHECK(db.openReadOnly(path), "reopen mbtiles RO");
        SqliteStmt stmt;
        CHECK(stmt.prepare(db,
            "SELECT zoom_level, tile_column, tile_row, length(tile_data) "
            "FROM tiles WHERE zoom_level = 5 AND tile_column = 18"),
            "prepare SELECT");
        CHECK(stmt.step(), "SELECT returns ROW");
        CHECK(stmt.columnInt64(0) == 5, "zoom_level=5");
        CHECK(stmt.columnInt64(1) == 18, "tile_column=18");
        CHECK(stmt.columnInt64(2) == 11, "tile_row=TMS-flipped=11");
        CHECK(stmt.columnInt64(3) == 6, "tile_data length=6 bytes");
    }

    // Best-effort cleanup.
    std::remove(path.c_str());

    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "regional_downloader_test: all checks passed\n");
    return 0;
}
