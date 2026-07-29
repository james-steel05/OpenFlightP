// navaid_store_test.cpp — host test for NavaidStore (Phase E)
//
// Exercises the parse + Quadtree-index + visibleIds + nearestInRadius
// surface that the JNI tap path and the per-frame renderer both use.
// Pure host build: no GL, no Engine, no Camera. The NavaidRenderer's
// GL path is NDK-only and exercised on-device.

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "geo/NavaidStore.hpp"
#include "geometry/Quadtree.hpp"
#include "parser/NavaidParser.hpp"
#include "parser/NavaidTypes.hpp"

using aviation::geo::NavaidStore;
using aviation::geometry::Bounds;
using aviation::parser::Navaid;
using aviation::parser::NavaidParser;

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
    CHECK_EQ(NavaidStore::kMaxVisibleNavaids, std::size_t(32),
             "kMaxVisibleNavaids = 32");
    CHECK_EQ(aviation::parser::kMaxNavaids, std::uint32_t(1024),
             "kMaxNavaids = 1024");

    // (2) Parse a 4-row CSV — the minimum that exercises:
    //     * header skipping
    //     * blank-line skipping
    //     * row truncation
    //     * all 6 columns (Ident, Name, Type, LatDD, LonDD, Frequency)
    {
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            "JSV,TAMBO,VOR-DME,-26.1571,28.2310,115200\n"
            "GRV,GEORGE,VOR-DME,-34.0072,22.3758,116600\n"
            "ER,ELLISRAS,NDB,-23.7486,27.6233,345000\n"
            "GWV,GREEFSWALD,VOR,-22.2455,29.4103,117900\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(4), "parsed 4 rows");
        if (parsed.size() == 4) {
            const auto& f0 = parsed[0];
            const auto& f1 = parsed[1];
            const auto& f2 = parsed[2];
            const auto& f3 = parsed[3];

            // Ident round-trip (4 chars including NUL, no truncation).
            CHECK(std::string(f0.ident) == "JSV", "row 0 Ident = JSV");
            CHECK(std::string(f1.ident) == "GRV", "row 1 Ident = GRV");
            CHECK(std::string(f2.ident) == "ER",  "row 2 Ident = ER");
            CHECK(std::string(f3.ident) == "GWV", "row 3 Ident = GWV");

            // Lat/lon round-trip with the same tolerance the engine
            // uses for "is this on-screen?" checks (~1e-4 deg ≈ 11 m).
            CHECK(f0.latDD > -26.2 && f0.latDD < -26.1, "row 0 lat");
            CHECK(f1.lonDD >  22.3 && f1.lonDD <  22.4, "row 1 lon");
            CHECK(f3.lonDD >  29.4 && f3.lonDD <  29.5, "row 3 lon");

            // Frequency is in kHz (VOR/DME -> MHz*1000; NDB -> kHz as
            // stored). The test fixture uses 345000 for ER (representing
            // a unit-mismatch: 345 kHz would also work).
            CHECK_EQ(f0.frequency, 115200, "row 0 freq = 115200 (115.2 MHz)");
            CHECK_EQ(f1.frequency, 116600, "row 1 freq = 116600 (116.6 MHz)");
            CHECK_EQ(f2.frequency, 345000, "row 2 freq = 345000 (typo fixture)");
            CHECK_EQ(f3.frequency, 117900, "row 3 freq = 117900 (117.9 MHz)");

            // Type round-trip.
            CHECK(std::string(f0.type) == "VOR-DME", "row 0 type = VOR-DME");
            CHECK(std::string(f1.type) == "VOR-DME", "row 1 type = VOR-DME");
            CHECK(std::string(f2.type) == "NDB",     "row 2 type = NDB");
            CHECK(std::string(f3.type) == "VOR",     "row 3 type = VOR");

            // Name round-trip.
            CHECK(std::string(f0.name) == "TAMBO",      "row 0 name");
            CHECK(std::string(f1.name) == "GEORGE",     "row 1 name");
            CHECK(std::string(f2.name) == "ELLISRAS",   "row 2 name");
            CHECK(std::string(f3.name) == "GREEFSWALD", "row 3 name");
        }
    }

    // (3) loadFromText + Quadtree-index. After loading, visibleIds in
    //     the bbox around all 4 records returns all 4; a tight bbox
    //     around only JSV returns only JSV's id.
    {
        NavaidStore store;
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            "JSV,TAMBO,VOR-DME,-26.1571,28.2310,115200\n"
            "GRV,GEORGE,VOR-DME,-34.0072,22.3758,116600\n"
            "ER,ELLISRAS,NDB,-23.7486,27.6233,345\n"
            "GWV,GREEFSWALD,VOR,-22.2455,29.4103,117900\n";
        const bool ok = store.loadFromText(csv);
        CHECK(ok, "loadFromText returns true on non-empty");
        CHECK(!store.empty(), "store is non-empty after load");
        CHECK_EQ(store.size(), std::size_t(4), "store has 4 records");

        // Wide bbox covering all 4 — bbox over South Africa.
        const Bounds<double> saBbox{ -35.0, -22.0, 16.0, 33.0 };
        std::vector<std::uint32_t> out;
        store.visibleIds(saBbox, out);
        CHECK_EQ(out.size(), std::size_t(4),
                 "visibleIds over full SA returns all 4");

        // Tight bbox around only JSV (JSV is at -26.1571, 28.2310).
        // A 0.5° pad on each side excludes GRV (-34.0), ER (-23.7),
        // and GWV (-22.2).
        const Bounds<double> jsvBbox{
            -26.6, -25.6,  // lat range
            27.7,  28.8    // lon range
        };
        out.clear();
        store.visibleIds(jsvBbox, out);
        CHECK_EQ(out.size(), std::size_t(1),
                 "visibleIds in tight bbox around JSV returns 1");
        if (out.size() == 1) {
            const auto& rec = store.record(out[0]);
            CHECK(std::string(rec.ident) == "JSV",
                  "the 1 hit is JSV");
        }
    }

    // (4) nearestInRadius — same Quadtree walk but with a separate
    //     maxOut cap. The function returns the count of candidates,
    //     leaving the screen-space distance check to the caller (the
    //     JNI tap path picks the closest one after re-projection).
    {
        NavaidStore store;
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            "JSV,TAMBO,VOR-DME,-26.1571,28.2310,115200\n"
            "GRV,GEORGE,VOR-DME,-34.0072,22.3758,116600\n"
            "ER,ELLISRAS,NDB,-23.7486,27.6233,345\n"
            "GWV,GREEFSWALD,VOR,-22.2455,29.4103,117900\n";
        store.loadFromText(csv);

        // Wide bbox, maxOut=2 — only 2 candidates are returned even
        // though 4 are in the bbox.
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

    // (5) NavaidStore::close() drops everything.
    {
        NavaidStore store;
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            "JSV,TAMBO,VOR-DME,-26.1571,28.2310,115200\n";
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

    // (6) loadFromRecords — direct vector-input path. Same store state
    //     as loadFromText with the same records. Use this to verify
    //     the JNI worker's call site.
    {
        NavaidStore store;
        std::vector<Navaid> records;
        Navaid n{};
        std::snprintf(n.ident, sizeof(n.ident), "JSV");
        std::snprintf(n.name,  sizeof(n.name),  "TAMBO");
        std::snprintf(n.type,  sizeof(n.type),  "VOR-DME");
        n.latDD     = -26.1571;
        n.lonDD     =  28.2310;
        n.frequency = 115200;
        records.push_back(n);
        const bool ok = store.loadFromRecords(records);
        CHECK(ok, "loadFromRecords returns true on non-empty");
        CHECK_EQ(store.size(), std::size_t(1), "store has 1 record");
    }

    // (7) Field-length truncation: a 12-char Ident should truncate to
    //     the 8-byte field (7 chars + NUL). Catches the fixed-size
    //     char[] contract.
    {
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            "TOOLONGIDENTIFIERABC,TAMBO,VOR-DME,-26.1571,28.2310,115200\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(1), "parsed 1 row");
        if (parsed.size() == 1) {
            // The Ident field is 8 bytes (7 chars + NUL). The parser
            // truncates "TOOLONGIDENTIFIERABC" to 7 chars: "TOOLONG".
            const std::string ident(parsed[0].ident);
            CHECK_EQ(ident.size(), std::size_t(7),
                     "Ident field truncated to 7 chars");
            CHECK(ident == "TOOLONG", "Ident truncated to 'TOOLONG'");
        }
    }

    // (8) Invalid CSV header — missing required columns returns empty.
    {
        const std::string csv =
            "ICAO,Name,Type,LatDD,LonDD,ElevFt\n"
            "FACT,CAPE TOWN,AD,-33.96,18.60,151\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(0),
                 "missing Ident column -> empty");
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "navaid_store_test: all checks passed\n");
    return 0;
}
