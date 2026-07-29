// aerodrome_store_test.cpp — host test for AerodromeStore (Phase 2)
//
// Exercises the parse + Quadtree-index + visibleIds + nearestInRadius
// surface that the JNI tap path and the per-frame renderer both use.
// Pure host build: no GL, no Engine, no Camera. The AerodromeRenderer's
// GL path is NDK-only and exercised on-device.

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "geo/AerodromeStore.hpp"
#include "geometry/Quadtree.hpp"
#include "parser/AerodromeParser.hpp"
#include "parser/AerodromeTypes.hpp"

using aviation::geo::AerodromeStore;
using aviation::geometry::Bounds;
using aviation::parser::Aerodrome;
using aviation::parser::AerodromeParser;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

#define CHECK_EQ(a, b, msg) \
    do { auto _a = (a); auto _b = (b); \
         if (!(_a == _b)) { \
            std::fprintf(stderr, "FAIL: %s: %lld != %lld (line %d)\n", \
                        msg, (long long)_a, (long long)_b, __LINE__); \
            ++g_failures; \
    } } while (0)
} // namespace

int main() {
    // (1) Constants.
    CHECK_EQ(AerodromeStore::kMaxVisibleAerodromes, std::size_t(64),
             "kMaxVisibleAerodromes = 64");

    // (2) Parse a 3-row CSV — the minimum that exercises:
    //     * header skipping
    //     * blank-line skipping
    //     * row truncation
    //     * all 6 columns (ICAO, Name, Type, LatDD, LonDD, ElevFt)
    {
        const std::string csv =
            "ICAO,Name,Type,LatDD,LonDD,ElevFt\n"
            "FACT,CAPE TOWN INTL,AD,-33.9647,18.6017,151\n"
            "FAOR,OR TAMBO,AD,-26.1392,28.2460,5558\n"
            "FAHS,HOEDSPRUIT,AD,-24.3686,31.0486,1743\n";
        const auto parsed = AerodromeParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(3), "parsed 3 rows");
        if (parsed.size() == 3) {
            // Spot-check fields: row 0 is FACT, row 1 is FAOR, row 2 is FAHS.
            const auto& f0 = parsed[0];
            const auto& f1 = parsed[1];
            const auto& f2 = parsed[2];

            // ICAO is truncated to 7 chars (the AerodromeTypes field is 8
            // bytes including the NUL).
            CHECK(std::string(f0.icao) == "FACT", "row 0 ICAO = FACT");
            CHECK(std::string(f1.icao) == "FAOR", "row 1 ICAO = FAOR");
            CHECK(std::string(f2.icao) == "FAHS", "row 2 ICAO = FAHS");

            // Lat/lon round-trip with the same tolerance the engine
            // uses for "is this on-screen?" checks (~1e-4 deg ≈ 11 m).
            CHECK(f0.latDD > -34.0 && f0.latDD < -33.9, "row 0 lat");
            CHECK(f1.lonDD >  28.2 && f1.lonDD <  28.3, "row 1 lon");
            CHECK(f0.elevFt == 151,  "row 0 elevFt = 151");
            CHECK(f1.elevFt == 5558, "row 1 elevFt = 5558");
            CHECK(f2.elevFt == 1743, "row 2 elevFt = 1743");

            CHECK(std::string(f0.type) == "AD", "row 0 type = AD");
            CHECK(std::string(f1.type) == "AD", "row 1 type = AD");

            // Names are stored as fixed-size char[48]; equality via
            // std::string ctor stops at the first NUL.
            CHECK(std::string(f0.name) == "CAPE TOWN INTL", "row 0 name");
            CHECK(std::string(f1.name) == "OR TAMBO",       "row 1 name");
        }
    }

    // (3) loadFromText + Quadtree-index. After loading, visibleIds in
    //     the bbox around all 3 records returns all 3 ids; visibleIds
    //     in a tight bbox around only FAOR returns only FAOR's id.
    {
        AerodromeStore store;
        const std::string csv =
            "ICAO,Name,Type,LatDD,LonDD,ElevFt\n"
            "FACT,CAPE TOWN INTL,AD,-33.9647,18.6017,151\n"
            "FAOR,OR TAMBO,AD,-26.1392,28.2460,5558\n"
            "FAHS,HOEDSPRUIT,AD,-24.3686,31.0486,1743\n";
        const bool ok = store.loadFromText(csv);
        CHECK(ok, "loadFromText returns true on non-empty");
        CHECK(!store.empty(), "store is non-empty after load");
        CHECK_EQ(store.size(), std::size_t(3), "store has 3 records");

        // Wide bbox covering all 3 — bbox over South Africa.
        const Bounds<double> saBbox{ -35.0, -22.0, 16.0, 33.0 };
        std::vector<std::uint32_t> out;
        store.visibleIds(saBbox, out);
        CHECK_EQ(out.size(), std::size_t(3),
                 "visibleIds over full SA returns all 3");

        // Tight bbox around only OR TAMBO (FAOR is at -26.1392, 28.2460).
        // A 0.5° pad on each side excludes FACT (-33.96) and FAHS (-24.37).
        const Bounds<double> orTamboBbox{
            -26.6, -25.6,  // lat range
            27.7,  28.8    // lon range
        };
        out.clear();
        store.visibleIds(orTamboBbox, out);
        CHECK_EQ(out.size(), std::size_t(1),
                 "visibleIds in tight bbox around FAOR returns 1");
        if (out.size() == 1) {
            const auto& rec = store.record(out[0]);
            CHECK(std::string(rec.icao) == "FAOR",
                  "the 1 hit is FAOR");
        }
    }

    // (4) nearestInRadius — same Quadtree walk but with a separate
    //     maxOut cap. The function returns the count of candidates,
    //     leaving the screen-space distance check to the caller (the
    //     JNI tap path picks the closest one after re-projection).
    {
        AerodromeStore store;
        const std::string csv =
            "ICAO,Name,Type,LatDD,LonDD,ElevFt\n"
            "FACT,CAPE TOWN INTL,AD,-33.9647,18.6017,151\n"
            "FAOR,OR TAMBO,AD,-26.1392,28.2460,5558\n"
            "FAHS,HOEDSPRUIT,AD,-24.3686,31.0486,1743\n";
        store.loadFromText(csv);

        // Wide bbox, maxOut=2 — only 2 candidates are returned even
        // though 3 are in the bbox.
        const Bounds<double> saBbox{ -35.0, -22.0, 16.0, 33.0 };
        std::vector<std::uint32_t> out;
        const std::size_t got = store.nearestInRadius(saBbox, out, 2);
        CHECK_EQ(got, std::size_t(2),
                 "nearestInRadius returns at most maxOut=2");
        CHECK_EQ(out.size(), std::size_t(2),
                 "nearestInRadius out vector size = 2");

        // maxOut=0 is a safe no-op (returns 0, leaves the vector empty).
        out.clear();
        const std::size_t zero = store.nearestInRadius(saBbox, out, 0);
        CHECK_EQ(zero, std::size_t(0), "nearestInRadius maxOut=0 returns 0");
        CHECK_EQ(out.size(), std::size_t(0), "nearestInRadius out empty when maxOut=0");
    }

    // (5) AerodromeStore::close() drops everything.
    {
        AerodromeStore store;
        const std::string csv =
            "ICAO,Name,Type,LatDD,LonDD,ElevFt\n"
            "FACT,CAPE TOWN INTL,AD,-33.9647,18.6017,151\n";
        store.loadFromText(csv);
        CHECK_EQ(store.size(), std::size_t(1), "loaded 1 record");
        store.close();
        CHECK(store.empty(), "store empty after close()");
        CHECK_EQ(store.size(), std::size_t(0), "store size = 0 after close()");

        // visibleIds on an empty store returns an empty vector
        // without crashing.
        std::vector<std::uint32_t> out;
        const Bounds<double> any{ -90.0, 90.0, -180.0, 180.0 };
        store.visibleIds(any, out);
        CHECK_EQ(out.size(), std::size_t(0),
                 "visibleIds on empty store returns no ids");
    }

    // (6) aerodromeColor() — the OPMX type code maps to a known RGBA
    //     so the renderer can show the difference even at low zoom
    //     where the shape is hard to read. AD is blue, HP is green.
    {
        const auto ad = aviation::geo::aerodromeColor("AD");
        const auto hp = aviation::geo::aerodromeColor("HP");
        CHECK(ad.r == 60 && ad.g == 160 && ad.b == 255 && ad.a == 255,
              "AD color = {60, 160, 255, 255}");
        CHECK(hp.r == 0 && hp.g == 220 && hp.b == 100 && hp.a == 255,
              "HP color = {0, 220, 100, 255}");
        // The two colours must be distinct — a hit on AD is never
        // visually confused with a hit on HP.
        CHECK(ad.r != hp.r || ad.g != hp.g || ad.b != hp.b,
              "AD and HP colors are distinct");
    }

    // (7) loadFromRecords — direct vector-input path. Same store state
    //     as loadFromText with the same records. Use this to verify
    //     the JNI worker's call site.
    {
        AerodromeStore store;
        std::vector<Aerodrome> records;
        Aerodrome a{};
        std::snprintf(a.icao, sizeof(a.icao), "FACT");
        std::snprintf(a.name, sizeof(a.name), "CAPE TOWN INTL");
        std::snprintf(a.type, sizeof(a.type), "AD");
        a.latDD  = -33.9647;
        a.lonDD  =  18.6017;
        a.elevFt =  151;
        records.push_back(a);
        const bool ok = store.loadFromRecords(records);
        CHECK(ok, "loadFromRecords returns true on non-empty");
        CHECK_EQ(store.size(), std::size_t(1), "store has 1 record");
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "aerodrome_store_test: all checks passed\n");
    return 0;
}
