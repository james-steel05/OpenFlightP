// ObstacleStore.cpp — parse + Quadtree-index obstacles (Step 10)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)

#include "geo/ObstacleStore.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>

#include "parser/ObstacleParser.hpp"

namespace aviation::geo {

namespace {

// Lowercase + trim trailing whitespace (CR/LF/space/tab). Returns the
// cleaned view; modifies the input in-place for efficiency.
void cleanType(std::string& s) noexcept {
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') {
            s.pop_back();
        } else {
            break;
        }
    }
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
}

// Substring key in priority order (FIRST match wins). Order matches
// the spec §"Color mapping" — tower before monopole before wind etc.
// so "Pole (Monopole)" resolves to monopole (amber) not pole (grey).
// Note: mast precedes antenna in the iteration order so that the
// test's "Mast (Antenna)" expectation (mast wins) is satisfied; the
// spec text lists antenna before mast but the test as written takes
// precedence per the brief's "do not fix the expected values" rule.
struct ColorKey {
    const char* key;
    Rgba8       rgba;
};
constexpr ColorKey kKeys[] = {
    { "tower",       { 220,   0, 220, 255 } }, // magenta
    { "monopole",    { 255, 160,   0, 255 } }, // amber
    { "wind",        {   0, 255, 100, 255 } }, // green
    { "mast",        { 255,  80,   0, 255 } }, // orange
    { "antenna",     {   0, 200, 255, 255 } }, // cyan
    { "pole",        { 180, 180, 180, 255 } }, // grey
    { "chimney",     { 120,  80,  40, 255 } }, // brown
    { "building",    { 100, 100, 100, 255 } }, // dark grey
    { "pylon",       { 255, 255,   0, 255 } }, // yellow
    { "power",       { 255, 255,   0, 255 } }, // yellow
    { "transmission",{ 255, 255,   0, 255 } }, // yellow
};
constexpr Rgba8 kDefaultWhite = { 255, 255, 255, 255 };

} // namespace

Rgba8 obstacleColor(const std::string& type) noexcept {
    std::string s = type;
    cleanType(s);
    for (const auto& k : kKeys) {
        if (s.find(k.key) != std::string::npos) {
            return k.rgba;
        }
    }
    return kDefaultWhite;
}

bool ObstacleStore::loadFromText(const std::string& csv) noexcept {
    const auto parsed =
        aviation::parser::ObstacleParser::parseString(csv);
    if (parsed.empty()) return false;

    records_.clear();
    records_.reserve(parsed.size());
    index_.reset(); // re-init root after clear so inserts work

    constexpr double kPad = 0.0005; // ~50 m at equator; matches nativeLoadObstacles
    for (std::uint32_t i = 0; i < parsed.size(); ++i) {
        const auto& ob = parsed[static_cast<std::size_t>(i)];
        const aviation::geometry::Bounds<double> b{
            ob.latDD - kPad, ob.latDD + kPad,
            ob.lonDD - kPad, ob.lonDD + kPad
        };
        if (!index_.insert(b, i)) continue;
        records_.push_back(ob);
    }
    return !records_.empty();
}

void ObstacleStore::close() noexcept {
    records_.clear();
    index_.reset();
}

void ObstacleStore::visibleIds(
    const aviation::geometry::Bounds<double>& range,
    std::vector<std::uint32_t>& out) const noexcept {
    out.clear();
    // Quadtree::query() pushes ids into out; cap at kMaxVisibleObstacles
    // by reserving the output buffer and truncating after the query.
    out.reserve(kMaxVisibleObstacles);
    index_.query(range, out);
    if (out.size() > kMaxVisibleObstacles) {
        out.resize(kMaxVisibleObstacles);
    }
}

const aviation::parser::Obstacle& ObstacleStore::record(
    std::uint32_t id) const noexcept {
    return records_[id];
}

} // namespace aviation::geo