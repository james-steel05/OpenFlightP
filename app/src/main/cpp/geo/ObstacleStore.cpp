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
    return loadFromRecords(parsed);
}

bool ObstacleStore::loadFromRecords(
    const std::vector<aviation::parser::Obstacle>& parsed) noexcept {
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

void ObstacleStore::setTypeFilter(std::uint32_t mask) noexcept {
    typeFilter_.store(mask, std::memory_order_relaxed);
}

std::uint32_t ObstacleStore::typeFilter() const noexcept {
    return typeFilter_.load(std::memory_order_relaxed);
}

// Map an obstacle type string to a single bit in the per-type mask.
// Bit order matches the row order used by the Java Filter panel:
//   bit 0 = Tower, 1 = Monopole, 2 = Wind, 3 = Mast,
//   bit 4 = Antenna, 5 = Pole, 6 = Chimney, 7 = Building,
//   bit 8 = Pylon (Power/Transmission), bit 9 = Other (default).
// Same substring match as the colour table (kKeys[]) — first
// matching key wins, so "Pole (Monopole)" resolves to monopole
// (bit 1), not pole (bit 5). Unknown types fall through to the
// "other" bucket.
namespace {
std::uint32_t obstacleTypeBit(const std::string& type) noexcept {
    std::string s = type;
    cleanType(s);
    auto has = [&](const char* k) {
        return s.find(k) != std::string::npos;
    };
    if (has("tower"))         return 1u << 0;
    if (has("monopole"))      return 1u << 1;
    if (has("wind"))          return 1u << 2;
    if (has("mast"))          return 1u << 3;
    if (has("antenna"))       return 1u << 4;
    if (has("pole"))          return 1u << 5;
    if (has("chimney"))       return 1u << 6;
    if (has("building"))      return 1u << 7;
    if (has("pylon") || has("power") || has("transmission")) return 1u << 8;
    return 1u << 9; // other
}
} // namespace

void ObstacleStore::visibleIds(
    const aviation::geometry::Bounds<double>& range,
    std::vector<std::uint32_t>& out) const noexcept {
    out.clear();
    // Quadtree::query() pushes ids into out; cap at kMaxVisibleObstacles
    // by reserving the output buffer and truncating after the query.
    out.reserve(kMaxVisibleObstacles);
    std::vector<std::uint32_t> raw;
    raw.reserve(kMaxVisibleObstacles);
    index_.query(range, raw);
    // Per-type filter: walk the candidate ids and keep only the ones
    // whose type bit is set in the current filter mask. The default
    // mask (0xFFFFFFFF, all on) skips the bit-test entirely via the
    // cheap "allOn" early-out so the common case stays a single
    // Quadtree walk with no per-id branching.
    const std::uint32_t mask = typeFilter_.load(std::memory_order_relaxed);
    const bool allOn = (mask == 0xFFFFFFFFu);
    if (allOn) {
        out = std::move(raw);
    } else {
        for (std::uint32_t id : raw) {
            if (id >= records_.size()) continue;
            const std::uint32_t bit = obstacleTypeBit(records_[id].type);
            if ((mask & bit) != 0u) out.push_back(id);
            if (out.size() >= kMaxVisibleObstacles) break;
        }
    }
    if (out.size() > kMaxVisibleObstacles) {
        out.resize(kMaxVisibleObstacles);
    }
}

const aviation::parser::Obstacle& ObstacleStore::record(
    std::uint32_t id) const noexcept {
    return records_[id];
}

} // namespace aviation::geo