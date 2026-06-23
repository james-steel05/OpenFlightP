// HgtParser.cpp — implementation (M4 / Step 6)
//
// Satisfies: T-FR-04

#include "terrain/HgtParser.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace aviation::terrain {

namespace {

// Returns true on success. `southSigned` is the southern edge of the
// tile in standard (North-positive) latitude, i.e. -28.0 for a tile
// named "S28E016".
bool parseName(const std::string& path, double& southSigned,
               double& westLon) noexcept {
    // Find the basename — last separator that exists in the path.
    std::size_t sep = path.find_last_of("/\\");
    const std::size_t base = (sep == std::string::npos) ? 0 : sep + 1;
    // Strip ".hgt" suffix if present.
    std::string name = path.substr(base);
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".hgt") == 0) {
        name.resize(name.size() - 4);
    }
    if (name.size() < 4) return false;
    const char ns = name[0];
    if (ns != 'N' && ns != 'S') return false;
    const char ew = name[name.size() - 3];
    if (ew != 'E' && ew != 'W') return false;
    // Parse the two integer fields. They are zero-padded to 2 or 3
    // digits depending on the file naming — we don't care, std::stoi
    // is whitespace-insensitive and accepts any positive integer.
    // NOTE: exceptions are disabled in the NDK build (-fno-exceptions),
    // so we cannot use try/catch around std::stoi. Instead, validate
    // that every character in each numeric substring is a decimal digit
    // before parsing; std::stoi will then succeed without throwing.
    auto isAllDigits = [](const std::string& s) noexcept {
        if (s.empty()) return false;
        for (char c : s) {
            if (c < '0' || c > '9') return false;
        }
        return true;
    };
    const std::string latStr = name.substr(1, name.size() - 4);
    const std::string lonStr = name.substr(name.size() - 2);
    if (!isAllDigits(latStr) || !isAllDigits(lonStr)) return false;
    const int latAbs = std::stoi(latStr);
    const int lonAbs = std::stoi(lonStr);
    southSigned = (ns == 'N') ? -latAbs : static_cast<double>(-latAbs);
    // Wait — for N tiles, the southern edge is -|lat| (still south);
    // for S tiles, the southern edge is -|lat| (also south). The
    // difference is only that the tile straddles the equator for
    // N00 tiles. Either way, southSigned = -|lat|.
    southSigned = -static_cast<double>(latAbs);
    westLon     = (ew == 'E')
                  ? static_cast<double>(lonAbs)
                  : static_cast<double>(-lonAbs);
    // Force the convention: southSigned in [-90, 0], westLon in (-180, 180].
    if (southSigned > 0.0)  southSigned = 0.0;
    if (southSigned < -90.0) southSigned = -90.0;
    if (westLon >= 180.0)    westLon -= 360.0;
    if (westLon <  -180.0)   westLon += 360.0;
    return true;
}

// Byte-swap a single big-endian int16_t to host order.
inline std::int16_t bswap16(std::int16_t v) noexcept {
    const std::uint16_t u = static_cast<std::uint16_t>(v);
    return static_cast<std::int16_t>((u >> 8) | (u << 8));
}

} // namespace

bool HgtParser::parseFile(const std::string& path, HgtTile& out) noexcept {
    out = HgtTile{};
    if (!parseName(path, out.southLatDegSigned, out.westLonDeg)) {
        return false;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    out.samples.assign(kHgtSampleCount, 0);
    // Read all samples at once — fastest path and the file fits in
    // ~14 MiB raw, well inside the per-tile cap.
    f.read(reinterpret_cast<char*>(out.samples.data()),
           static_cast<std::streamsize>(kHgtFileBytes));
    if (f.gcount() != static_cast<std::streamsize>(kHgtFileBytes)) {
        out = HgtTile{};
        return false;
    }
    // Byte-swap big-endian → host. On little-endian hosts (Android
    // arm64, x86_64) this is required; on a hypothetical big-endian
    // host the swap is a no-op and bswap16 is still a well-defined
    // identity (we just check the byte order and skip if equal).
    static const std::uint16_t kProbe = 0x0001;
    const bool hostIsLittle = *reinterpret_cast<const unsigned char*>(&kProbe) == 0x01;
    if (hostIsLittle) {
        for (std::size_t i = 0; i < out.samples.size(); ++i) {
            out.samples[i] = bswap16(out.samples[i]);
        }
    }
    return true;
}

} // namespace aviation::terrain
