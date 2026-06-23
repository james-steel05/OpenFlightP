// ObstacleTypes.hpp — typed models for SACAA obstacles (M3 / Step 3)
//
// Satisfies: O-FR-03 (SACAA Obstacle Profiler — "Data Ingestion: Must parse
//            the official South African Obstacle File spreadsheet exported
//            as a clean CSV format.")

#pragma once

#include <cstdint>
#include <string>

namespace aviation::parser {

struct Obstacle {
    std::string id;          // CAA_ID
    std::string type;        // Type (Pole, Mast, ...)
    std::string name;        // SiteName
    std::string status;      // Status (CONSTRUCTED, APPROVED, ...)
    double      latDD = 0.0; // signed decimal latitude (negative = south)
    double      lonDD = 0.0; // signed decimal longitude (positive = east)
    double      heightM = 0.0;
    double      elevM   = 0.0;
};

// Hard upper bound (DO-178C §3.2). The June 2026 SACAA file has ~39,942
// rows; we leave headroom to 50,000.
constexpr std::uint32_t kMaxObstacles = 50'000;

} // namespace aviation::parser