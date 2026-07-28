// AerodromeTypes.hpp — typed models for OPMX-derived aerodromes/helistops
//                       (Phase 2)
//
// Source: app/src/main/assets/ZA-aerodromes.csv, generated once by
// app/scripts/ofmx_to_csv.py from the OPMX (OpenFlightMaps) XML
// snapshot. Columns: ICAO,Name,Type,LatDD,LonDD,ElevFt.
//
// We use fixed-size char arrays (not std::string) so the AerodromeStore
// can hold a dense array of these records with zero heap traffic and so
// the JNI tap path can return data through an out-param struct by raw
// memcpy (no copy-ctor surprises). Lengths are chosen to fit the OPMX
// FA region: ICAO is always 4 chars (FACT, FAOR, FYWH, ...), Type is
// 2 or 3, Name in the June 2026 OPMX is at most ~40 chars in practice
// but 48 leaves headroom for future fields.

#pragma once

#include <array>
#include <cstdint>

namespace aviation::parser {

struct Aerodrome {
    std::uint32_t id       = 0;  // Quadtree index (assigned at load)
    double        latDD    = 0.0; // signed decimal latitude (negative = south)
    double        lonDD    = 0.0; // signed decimal longitude (positive = east)
    int           elevFt   = 0;   // elevation in feet
    // Fixed-size NUL-terminated fields. We use char arrays (not
    // std::string) so an std::vector<Aerodrome> in the store does not
    // allocate per element and the JNI tap path can memcpy the struct
    // into its out-param without deep-copying each string.
    char icao[8]  = {};           // null-terminated; truncates 7+ chars
    char name[48] = {};           // null-terminated; truncates 47+ chars
    char type[4]  = {};           // null-terminated; "AD" or "HP"
};

static_assert(sizeof(Aerodrome) <= 96, "Aerodrome must stay compact for the dense store");

// Hard upper bound (DO-178C §3.2). The OPMX FA region has ~461
// aerodrome records; we leave headroom to 2000.
constexpr std::uint32_t kMaxAerodromes = 2000;

} // namespace aviation::parser
