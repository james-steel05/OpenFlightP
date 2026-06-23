// OpenAirParser.hpp — OpenAir text parser (M3 / Step 3)
//
// Satisfies: V-FR-02

#pragma once

#include <string>
#include <vector>

#include "parser/AirspaceTypes.hpp"

namespace aviation::parser {

class OpenAirParser {
public:
    OpenAirParser() = delete;

    // Parse an OpenAir file from disk. Returns up to kMaxAirspaces
    // records (DO-178C §3.2). Lines that can't be parsed are silently
    // skipped — OpenAir files in the wild are noisy.
    static std::vector<Airspace> parseFile(const std::string& path) noexcept;

    // Parse from a caller-supplied string. Exposed for testing.
    static std::vector<Airspace> parseString(const std::string& text) noexcept;
};

} // namespace aviation::parser