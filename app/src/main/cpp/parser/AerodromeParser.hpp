// AerodromeParser.hpp — OPMX-derived aerodrome CSV parser (Phase 2)

#pragma once

#include <string>
#include <vector>

#include "parser/AerodromeTypes.hpp"

namespace aviation::parser {

class AerodromeParser {
public:
    AerodromeParser() = delete;

    // Parse a ZA-aerodromes.csv payload. Returns up to kMaxAerodromes
    // records (DO-178C §3.2). Rows with missing critical fields
    // (ICAO, LatDD, LonDD) are skipped silently — the OPMX source has
    // a small number of partial rows that we drop.
    //
    // CSV is well-formed: comma-separated, no embedded newlines, no
    // quoting in the FA region records. A simple comma split suffices.
    static std::vector<Aerodrome> parseString(const std::string& csv) noexcept;

    // Filesystem path variant. Exposed for tests; the bundled-asset
    // path uses parseString via AAssetManager (see native-lib.cpp).
    static std::vector<Aerodrome> parseFile(const std::string& path) noexcept;
};

} // namespace aviation::parser
