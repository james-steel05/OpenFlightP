// RegionalDownloader.hpp — Bounding-box → MBTiles batch downloader (M2 / Step 5)
//
// Satisfies: H-FR-01 ("Regional Downloader: The system must accept a
//            geographical bounding box, calculate intersecting tile
//            coordinates for zoom levels 5 through 11, and batch
//            download them into a target local .mbtiles container.")

#pragma once

#include <cstdint>
#include <string>

namespace aviation::storage {

class NetworkFetcher;     // fwd
class SqliteDb;           // fwd
class SqliteStmt;         // fwd

class RegionalDownloader {
public:
    RegionalDownloader() noexcept;
    ~RegionalDownloader() noexcept;

    RegionalDownloader(const RegionalDownloader&)            = delete;
    RegionalDownloader& operator=(const RegionalDownloader&) = delete;

    // The default tile URL template. Subdomains ({s}) are a, b, c.
    static const char* kDefaultTileUrlTemplate;

    // Hard upper bound on the number of tiles any single batch can
    // touch (DO-178C §3.2). At z=11 the SA frame ~ 2500 tiles; 16384
    // is the next power of two above that with headroom.
    static constexpr std::uint32_t kMaxTilesPerBatch = 16'384;

    // Setter for the URL template. Pass an empty string to revert to
    // the default.
    void setTileUrlTemplate(const std::string& tmpl) noexcept;

    // Download every tile in `[zMin, zMax]` that intersects the bounding
    // box and write the response bytes to `outputPath` (a fresh MBTiles
    // container — any existing file at that path is overwritten).
    // Returns the number of tiles successfully written, or a negative
    // value on setup failure (-1: file open, -2: schema, -3: fetcher
    // not attached).
    //
    // `fetcher` must outlive this call; the downloader holds a pointer
    // but does not take ownership.
    int download(NetworkFetcher& fetcher,
                 double minLatDeg, double maxLatDeg,
                 double minLonDeg, double maxLonDeg,
                 int    zMin, int    zMax,
                 const std::string& outputPath) noexcept;

private:
    std::string tileUrlTemplate_;

    // Inner write-side helper.
    class MbtilesWriter;
    MbtilesWriter* writer_ = nullptr;
};

} // namespace aviation::storage
