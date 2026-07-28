// NavaidParser.hpp — OFMX-derived navaid CSV parser (Phase E)

#pragma once

#include <string>
#include <vector>

#include "parser/NavaidTypes.hpp"

namespace aviation::parser {

class NavaidParser {
public:
    NavaidParser() = delete;

    // Parse a ZA-navaids.csv payload. Returns up to kMaxNavaids records
    // (DO-178C §3.2). Rows with missing critical fields (Ident, LatDD,
    // LonDD) are skipped silently — the OFMX source has a small number
    // of partial rows that we drop.
    //
    // CSV is well-formed: comma-separated, no embedded newlines, no
    // quoting in the FA region records. A simple comma split suffices.
    static std::vector<Navaid> parseString(const std::string& csv) noexcept;

    // Filesystem path variant. Exposed for tests; the bundled-asset
    // path uses parseString via AAssetManager (see native-lib.cpp).
    static std::vector<Navaid> parseFile(const std::string& path) noexcept;
};

} // namespace aviation::parser
