// HgtParser.hpp — NASADEM .hgt file reader (M4 / Step 6)
//
// Satisfies: T-FR-04 ("HGT Extraction: Read native 16-bit signed big-endian
//            integer grids directly from downloaded 1-arc-second NASADEM
//            .hgt files.").
//
// Pure function — no state, no caching. The ElevationProvider handles
// caching; this layer just deserialises one tile from disk.

#pragma once

#include <string>

#include "terrain/HgtTypes.hpp"

namespace aviation::terrain {

class HgtParser {
public:
    HgtParser() = delete;

    // Read a NASADEM .hgt file from `path` into `out`.
    // Returns true on success. On failure `out` is left invalid
    // (samples vector is empty) and the reason is silently dropped —
    // the caller (ElevationProvider) is expected to log via its
    // own JNI / logcat path.
    //
    // The tile's origin (southLatDegSigned, westLonDeg) is parsed
    // from the filename per the NASADEM naming convention:
    //   N{lat}E{lon}.hgt  → southLat = -(lat),  westLon =  lon
    //   S{lat}E{lon}.hgt  → southLat = -(lat),  westLon =  lon
    // (Both hemispheres have signed lat; only lon carries an explicit
    // E/W. The southern-hemisphere is the project's primary case.)
    //
    // All 2-byte samples are byte-swapped from big-endian to host
    // order. The kHgtNoData sentinel (-32768) is preserved unchanged.
    static bool parseFile(const std::string& path, HgtTile& out) noexcept;
};

} // namespace aviation::terrain
