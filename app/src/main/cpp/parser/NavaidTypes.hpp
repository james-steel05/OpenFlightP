// NavaidTypes.hpp — typed models for OFMX-derived VOR/DME/NDB
//                   navigational aids (Phase E)
//
// Source: app/src/main/assets/ZA-navaids.csv, generated once by
// app/scripts/navaid_to_csv.py from the OFMX (OpenFlightMaps) XML
// snapshot. Columns: Ident,Name,Type,LatDD,LonDD,Frequency.
//
// Fixed-size char arrays (not std::string) so the NavaidStore can hold
// a dense array with zero per-element heap traffic and the JNI tap
// path can memcpy the struct into its out-param without deep-copying.
// Lengths are chosen to fit the OFMX FA region: Ident is 2-4 chars
// (JSV, GRV, ER, ...), Type is up to 7 (VOR-DME), Name in the June
// 2026 OFMX is at most ~30 chars in practice but 48 leaves headroom.

#pragma once

#include <cstdint>

namespace aviation::parser {

struct Navaid {
    std::uint32_t id         = 0;  // Quadtree index (assigned at load)
    double        latDD      = 0.0; // signed decimal latitude (negative = south)
    double        lonDD      = 0.0; // signed decimal longitude (positive = east)
    int           frequency  = 0;  // in kHz (VOR 108-117.95 MHz -> 108000-117950)
    // Fixed-size NUL-terminated fields. See AerodromeTypes.hpp header
    // for the rationale (dense store + memcpy-friendly JNI out-param).
    char ident[8]  = {};           // null-terminated; truncates 7+ chars
    char name [48] = {};           // null-terminated; truncates 47+ chars
    char type [8]  = {};           // null-terminated; "VOR" / "VOR-DME" / "DME" / "NDB" / "TACAN"
};

static_assert(sizeof(Navaid) <= 96, "Navaid must stay compact for the dense store");

// Hard upper bound (DO-178C §3.2). The OFMX FA region has ~40 VORs +
// 30 DMEs (paired) + 13 NDBs = 53 facilities; we leave headroom to
// 1024. (Smaller than kMaxAerodromes=2000 because Navaids are sparser
// globally.)
constexpr std::uint32_t kMaxNavaids = 1024;

} // namespace aviation::parser
