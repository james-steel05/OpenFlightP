// RegionalDownloader.cpp — implementation (M2 / Step 5)
//
// Satisfies: H-FR-01

#include "storage/RegionalDownloader.hpp"

#include "geometry/WebMercator.hpp"
#include "storage/NetworkFetcher.hpp"
#include "storage/SqliteDb.hpp"
#include "storage/TileTypes.hpp"

#include <sqlite3.h>  // sqlite3_exec, sqlite3_free, SQLITE_OK for the schema DDL path

#include <android/log.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace aviation::storage {

namespace {

constexpr const char* kLogTag = "AviationRegDl";

// Standard MBTiles schema — see https://github.com/mapbox/mbtiles-spec
// for the exact DDL. tile_data is the raw tile image bytes; tile_row
// is TMS-flipped relative to Slippy Map Y (see MbtilesWriter::write).
constexpr const char* kCreateTilesSql =
    "CREATE TABLE IF NOT EXISTS tiles ("
    "  zoom_level  INTEGER NOT NULL,"
    "  tile_column INTEGER NOT NULL,"
    "  tile_row    INTEGER NOT NULL,"
    "  tile_data   BLOB    NOT NULL,"
    "  PRIMARY KEY (zoom_level, tile_column, tile_row)"
    ");";

constexpr const char* kCreateMetadataSql =
    "CREATE TABLE IF NOT EXISTS metadata ("
    "  name  TEXT NOT NULL PRIMARY KEY,"
    "  value TEXT NOT NULL"
    ");";

constexpr const char* kInsertTileSql =
    "INSERT OR REPLACE INTO tiles "
    "(zoom_level, tile_column, tile_row, tile_data) VALUES (?, ?, ?, ?);";

constexpr const char* kInsertMetaSql =
    "INSERT OR REPLACE INTO metadata (name, value) VALUES (?, ?);";

} // namespace

const char* RegionalDownloader::kDefaultTileUrlTemplate =
    "https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png";

// Inner class — full definition here so the header stays sqlite-free.
class RegionalDownloader::MbtilesWriter {
public:
    MbtilesWriter() noexcept = default;
    ~MbtilesWriter() noexcept { close(); }

    MbtilesWriter(const MbtilesWriter&)            = delete;
    MbtilesWriter& operator=(const MbtilesWriter&) = delete;

    bool open(const std::string& path) noexcept {
        close();
        db_ = new SqliteDb();
        // Open read-write; SqliteDb will create the file if missing.
        if (!db_->openReadWrite(path)) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "openReadWrite(%s) failed: %s",
                                path.c_str(), db_->lastError());
            close();
            return false;
        }
        // Create the schema (idempotent if a previous partial file exists).
        char* errmsg = nullptr;
        if (sqlite3_exec(db_->raw(), kCreateTilesSql, nullptr, nullptr, &errmsg) != SQLITE_OK) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "CREATE tiles failed: %s", errmsg);
            sqlite3_free(errmsg);
            close();
            return false;
        }
        if (sqlite3_exec(db_->raw(), kCreateMetadataSql, nullptr, nullptr, &errmsg) != SQLITE_OK) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "CREATE metadata failed: %s", errmsg);
            sqlite3_free(errmsg);
            close();
            return false;
        }
        if (!stmt_.prepare(*db_, kInsertTileSql)) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "prepare INSERT failed: %s",
                                stmt_.lastError());
            close();
            return false;
        }
        writeMeta("name",    "openflightp-regional");
        writeMeta("format",  "png");
        writeMeta("minzoom", "5");
        writeMeta("maxzoom", "11");
        writeMeta("type",    "overlay");
        return true;
    }

    bool write(int z, std::uint32_t x, std::uint32_t slippyY,
               const std::uint8_t* data, std::size_t bytes) noexcept {
        if (db_ == nullptr || !stmt_.isPrepared()) return false;
        if (data == nullptr || bytes == 0) return false;
        // MBTiles tile_row is TMS-flipped: stored = (2^z - 1) - slippyY.
        const std::uint64_t tmsRow =
            (static_cast<std::uint64_t>(1) << z) - 1ULL
            - static_cast<std::uint64_t>(slippyY);
        stmt_.bindInt(1, z);
        stmt_.bindInt(2, static_cast<std::int64_t>(x));
        stmt_.bindInt(3, static_cast<std::int64_t>(tmsRow));
        stmt_.bindBlob(4, data, bytes);
        const bool ok = stmt_.step();
        stmt_.reset();
        return ok; // step() returns true on ROW for INSERT, which is fine.
    }

    void close() noexcept {
        stmt_.finalize();
        if (db_ != nullptr) { delete db_; db_ = nullptr; }
    }

private:
    void writeMeta(const char* name, const char* value) noexcept {
        SqliteStmt meta;
        if (!meta.prepare(*db_, kInsertMetaSql)) return;
        meta.bindText(1, name, std::strlen(name));
        meta.bindText(2, value, std::strlen(value));
        meta.step();
        meta.reset();
    }

    SqliteDb*   db_   = nullptr;
    SqliteStmt  stmt_;
};

RegionalDownloader::RegionalDownloader() noexcept
    : tileUrlTemplate_(kDefaultTileUrlTemplate) {}

RegionalDownloader::~RegionalDownloader() noexcept {
    if (writer_ != nullptr) { delete writer_; writer_ = nullptr; }
}

void RegionalDownloader::setTileUrlTemplate(const std::string& tmpl) noexcept {
    tileUrlTemplate_ = tmpl.empty() ? std::string(kDefaultTileUrlTemplate) : tmpl;
}

// Replace {s} / {z} / {x} / {y} placeholders. The {s} placeholder
// rotates through "a", "b", "c" deterministically per tile so adjacent
// requests don't always hit the same subdomain.
static std::string buildUrl(const std::string& tmpl,
                            int z, std::uint32_t x, std::uint32_t y,
                            std::uint32_t counter) noexcept {
    std::string out;
    out.reserve(tmpl.size() + 8);
    for (std::size_t i = 0; i < tmpl.size(); ++i) {
        const char c = tmpl[i];
        if (c == '{' && i + 2 < tmpl.size()) {
            if (tmpl[i + 1] == 's' && tmpl[i + 2] == '}') {
                const char sub = static_cast<char>('a' + (counter % 3));
                out.push_back(sub);
                i += 2; continue;
            }
            if (tmpl[i + 1] == 'z' && tmpl[i + 2] == '}') {
                out.append(std::to_string(z));
                i += 2; continue;
            }
            if (tmpl[i + 1] == 'x' && tmpl[i + 2] == '}') {
                out.append(std::to_string(x));
                i += 2; continue;
            }
            if (tmpl[i + 1] == 'y' && tmpl[i + 2] == '}') {
                out.append(std::to_string(y));
                i += 2; continue;
            }
        }
        out.push_back(c);
    }
    return out;
}

int RegionalDownloader::download(NetworkFetcher& fetcher,
                                 double minLatDeg, double maxLatDeg,
                                 double minLonDeg, double maxLonDeg,
                                 int    zMin, int    zMax,
                                 const std::string& outputPath) noexcept {
    if (!fetcher.isAttached()) return -3;
    if (zMin < 0) zMin = 0;
    if (zMax > 30) zMax = 30;
    if (zMax < zMin) std::swap(zMin, zMax);

    __android_log_print(ANDROID_LOG_INFO, kLogTag,
        "download START  bbox=(%.4f, %.4f) to (%.4f, %.4f)  zoom=%d..%d  output='%s'",
        minLatDeg, minLonDeg, maxLatDeg, maxLonDeg, zMin, zMax, outputPath.c_str());
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
        "  tile URL template: %s", tileUrlTemplate_.c_str());

    if (writer_ != nullptr) { delete writer_; writer_ = nullptr; }
    writer_ = new MbtilesWriter();
    if (!writer_->open(outputPath)) {
        delete writer_; writer_ = nullptr;
        return -1;
    }

    int written = 0;
    std::uint32_t counter = 0;
    for (int z = zMin; z <= zMax; ++z) {
        // Compute the (x, y) range that intersects the bounding box.
        // The project convention is north-positive latitude (matches
        // `geometry::kSAFrame{-35, -22, 16, 33}` and the slippy inverse
        // projection), so the northern edge is `maxLatDeg` and the
        // western edge is `minLonDeg`.
        const auto nw = aviation::geometry::Mercator::deg2num(maxLatDeg, minLonDeg, z);
        const auto se = aviation::geometry::Mercator::deg2num(minLatDeg, maxLonDeg, z);
        const std::uint32_t xMin = std::min(nw.first,  se.first);
        const std::uint32_t xMax = std::max(nw.first,  se.first);
        const std::uint32_t yMin = std::min(nw.second, se.second);
        const std::uint32_t yMax = std::max(nw.second, se.second);
        const std::uint64_t xCount = static_cast<std::uint64_t>(xMax) - xMin + 1ULL;
        const std::uint64_t yCount = static_cast<std::uint64_t>(yMax) - yMin + 1ULL;
        const std::uint64_t total  = xCount * yCount;
        if (total > kMaxTilesPerBatch) {
            __android_log_print(ANDROID_LOG_WARN, kLogTag,
                "z=%d would write %llu tiles, exceeds cap %u; skipping",
                z, static_cast<unsigned long long>(total),
                static_cast<unsigned>(kMaxTilesPerBatch));
            continue;
        }
        for (std::uint64_t yi = 0; yi < yCount; ++yi) {
            const std::uint32_t y = yMin + static_cast<std::uint32_t>(yi);
            for (std::uint64_t xi = 0; xi < xCount; ++xi) {
                const std::uint32_t x = xMin + static_cast<std::uint32_t>(xi);
                const std::string url = buildUrl(tileUrlTemplate_, z, x, y, counter);
                __android_log_print(ANDROID_LOG_INFO, kLogTag,
                    "[%d/%d] fetching  %s", z, counter, url.c_str());
                const TileBlob b = fetcher.fetch(url);
                if (!b.bytes.empty()) {
                    const bool ins = writer_->write(z, x, y, b.bytes.data(), b.bytes.size());
                    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "  -> %s  %zu bytes  write=%s",
                        ins ? "OK" : "FAIL",
                        static_cast<std::size_t>(b.bytes.size()),
                        ins ? "inserted" : "rejected");
                    if (ins) ++written;
                } else {
                    __android_log_print(ANDROID_LOG_WARN, kLogTag,
                        "  -> MISS  empty blob (HTTP error or network unavailable)");
                }
                ++counter;
            }
        }
    }
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
        "download complete: %d / %d tiles written to '%s'",
        written, counter, outputPath.c_str());
    return written;
}

} // namespace aviation::storage
