// navaid_parser_test.cpp — focused unit tests for NavaidParser (Phase E)
//
// Complements navaid_store_test.cpp (which exercises parser+store
// together) with parser-only edge cases:
//   * empty input
//   * header-only input
//   * missing optional columns (Name, Type, Frequency)
//   * bad lat/lon strings (skip the row, don't crash)
//   * empty Ident (skip the row)
//   * row with bad Frequency (defaults to 0, doesn't drop the row)

#include <cstdio>
#include <string>
#include <vector>

#include "parser/NavaidParser.hpp"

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
    // (1) Empty input -> empty output (no crash, no allocs in steady state).
    {
        const auto parsed = NavaidParser::parseString("");
        CHECK_EQ(parsed.size(), std::size_t(0), "empty CSV -> 0 records");
    }

    // (2) Header-only input -> empty output.
    {
        const std::string csv = "Ident,Name,Type,LatDD,LonDD,Frequency\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(0), "header-only CSV -> 0 records");
    }

    // (3) Missing optional columns. The parser only requires Ident +
    //     LatDD + LonDD. Name / Type / Frequency may be missing.
    {
        const std::string csv =
            "Ident,LatDD,LonDD\n"
            "JSV,-26.1571,28.2310\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(1),
                 "missing optional cols -> 1 record");
        if (parsed.size() == 1) {
            CHECK(std::string(parsed[0].ident) == "JSV", "Ident = JSV");
            CHECK(parsed[0].name[0] == '\0',         "Name empty");
            CHECK(parsed[0].type[0] == '\0',         "Type empty");
            CHECK_EQ(parsed[0].frequency, 0,         "Frequency defaults to 0");
        }
    }

    // (4) Bad lat/lon strings — the row is dropped, not crashed.
    {
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            "JSV,TAMBO,VOR-DME,not-a-number,28.2310,115200\n"
            "GRV,GEORGE,VOR-DME,-34.0072,not-a-number,116600\n"
            "ER,ELLISRAS,NDB,-23.7486,27.6233,345\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(1),
                 "two rows with bad lat/lon dropped, 1 valid row kept");
        if (parsed.size() == 1) {
            CHECK(std::string(parsed[0].ident) == "ER", "the valid row is ER");
        }
    }

    // (5) Empty Ident — the row is dropped.
    {
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            ",TAMBO,VOR-DME,-26.1571,28.2310,115200\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(0),
                 "empty Ident -> row dropped");
    }

    // (6) Bad Frequency string — Frequency defaults to 0, row kept.
    {
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            "JSV,TAMBO,VOR-DME,-26.1571,28.2310,not-a-number\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(1),
                 "bad Frequency -> row kept with freq=0");
        if (parsed.size() == 1) {
            CHECK_EQ(parsed[0].frequency, 0, "Frequency defaults to 0");
        }
    }

    // (7) Blank lines in the middle of the CSV are skipped (not parsed
    //     as empty rows).
    {
        const std::string csv =
            "Ident,Name,Type,LatDD,LonDD,Frequency\n"
            "JSV,TAMBO,VOR-DME,-26.1571,28.2310,115200\n"
            "\n"
            "\n"
            "GRV,GEORGE,VOR-DME,-34.0072,22.3758,116600\n";
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(2),
                 "blank lines between rows skipped");
    }

    // (8) Cap at kMaxNavaids (1024). Build a 2000-row CSV and assert
    //     the parser stops at 1024 (DO-178C §3.2 upper bound).
    {
        std::string csv = "Ident,Name,Type,LatDD,LonDD,Frequency\n";
        for (int i = 0; i < 2000; ++i) {
            csv += "X" + std::to_string(i) + ",NAME,VOR,-26.0,28.0,115200\n";
        }
        const auto parsed = NavaidParser::parseString(csv);
        CHECK_EQ(parsed.size(), std::size_t(aviation::parser::kMaxNavaids),
                 "parser caps at kMaxNavaids records");
    }

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "navaid_parser_test: all checks passed\n");
    return 0;
}
