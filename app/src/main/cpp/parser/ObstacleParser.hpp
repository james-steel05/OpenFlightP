// ObstacleParser.hpp — SACAA CSV obstacle parser (M3 / Step 3)
//
// Satisfies: O-FR-03

#pragma once

#include <string>
#include <vector>

#include "parser/ObstacleTypes.hpp"

namespace aviation::parser {

class ObstacleParser {
public:
    ObstacleParser() = delete;

    // Parse a SACAA obstacle CSV. Returns up to kMaxObstacles records
    // (DO-178C §3.2). Rows with missing critical fields are skipped.
    static std::vector<Obstacle> parseFile(const std::string& path) noexcept;

    // Parse from a caller-supplied string. Exposed for testing.
    static std::vector<Obstacle> parseString(const std::string& csv) noexcept;
};

} // namespace aviation::parser