// AerodromeStore.cpp — parse + Quadtree-index aerodromes (Phase 2)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Mirror of ObstacleStore (Step 10). Same Quadtree pattern, same
// per-record AABB pad (~50 m), same visibleIds truncation to the
// per-frame cap. The only new method is nearestInRadius, which is
// visibleIds with an extra output cap so the JNI tap path can do a
// screen-space distance check on a small candidate set without
// sorting the full visible list.

#include "geo/AerodromeStore.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "parser/AerodromeParser.hpp"

namespace aviation::geo {

namespace {

// Trim trailing CR/LF/space/tab.
void rtrim(std::string& s) noexcept {
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') {
            s.pop_back();
        } else {
            break;
        }
    }
}

} // namespace

Rgba8 aerodromeColor(const std::string& type) noexcept {
    // Type-coded colour for the marker. The renderer reads this
    // once per record and uploads the result as a per-record
    // uniform (u_color). AD draws blue with no glyph, HP draws
    // green with a white "H" letter inside the circle — the
    // fragment shader builds the H procedurally and gates on a
    // per-record u_showH flag.
    std::string t = type;
    rtrim(t);
    if (t == "HP") {
        return Rgba8{ 0,   220, 100, 255 };
    }
    // AD (default)
    return Rgba8{ 60,  160, 255, 255 };
}

bool AerodromeStore::loadFromText(const std::string& csv) noexcept {
    const auto parsed = aviation::parser::AerodromeParser::parseString(csv);
    return loadFromRecords(parsed);
}

bool AerodromeStore::loadFromRecords(
    const std::vector<aviation::parser::Aerodrome>& parsed) noexcept {
    if (parsed.empty()) return false;

    records_.clear();
    records_.reserve(parsed.size());
    index_.reset(); // re-init root after clear so inserts work

    constexpr double kPad = 0.0005; // ~50 m at equator; matches ObstacleStore
    for (std::uint32_t i = 0; i < parsed.size(); ++i) {
        const auto& a = parsed[static_cast<std::size_t>(i)];
        const aviation::geometry::Bounds<double> b{
            a.latDD - kPad, a.latDD + kPad,
            a.lonDD - kPad, a.lonDD + kPad
        };
        if (!index_.insert(b, i)) continue;
        records_.push_back(a);
    }
    return !records_.empty();
}

void AerodromeStore::close() noexcept {
    records_.clear();
    index_.reset();
}

void AerodromeStore::setTypeFilter(std::uint32_t mask) noexcept {
    typeFilter_.store(mask, std::memory_order_relaxed);
}

std::uint32_t AerodromeStore::typeFilter() const noexcept {
    return typeFilter_.load(std::memory_order_relaxed);
}

// Map a facility type string to a single bit in the per-type mask.
// Bit order matches the FilterSidePanel constants: 0 = AD, 1 = HP.
// Anything that isn't "HP" is treated as AD (the source is the
// OPMX Type field which is either "AD" or "HP").
namespace {
std::uint32_t aerodromeTypeBit(const char type[4]) noexcept {
    if (type[0] == 'H' && type[1] == 'P') return 1u << 1;
    return 1u << 0;
}
} // namespace

void AerodromeStore::visibleIds(
    const aviation::geometry::Bounds<double>& range,
    std::vector<std::uint32_t>& out) const noexcept {
    out.clear();
    out.reserve(kMaxVisibleAerodromes);
    std::vector<std::uint32_t> raw;
    raw.reserve(kMaxVisibleAerodromes);
    index_.query(range, raw);
    // Per-type filter — same pattern as ObstacleStore::visibleIds.
    // Default mask is "all on" so the common case short-circuits
    // into a single Quadtree walk with no per-id branching.
    const std::uint32_t mask = typeFilter_.load(std::memory_order_relaxed);
    const bool allOn = (mask == 0xFFFFFFFFu);
    if (allOn) {
        out = std::move(raw);
    } else {
        for (std::uint32_t id : raw) {
            if (id >= records_.size()) continue;
            const std::uint32_t bit = aerodromeTypeBit(records_[id].type);
            if ((mask & bit) != 0u) out.push_back(id);
            if (out.size() >= kMaxVisibleAerodromes) break;
        }
    }
    if (out.size() > kMaxVisibleAerodromes) {
        out.resize(kMaxVisibleAerodromes);
    }
}

std::size_t AerodromeStore::nearestInRadius(
    const aviation::geometry::Bounds<double>& range,
    std::vector<std::uint32_t>& out,
    std::size_t maxOut) const noexcept {
    out.clear();
    if (maxOut == 0) return 0;
    out.reserve(maxOut);
    index_.query(range, out);
    if (out.size() > maxOut) {
        out.resize(maxOut);
    }
    return out.size();
}

const aviation::parser::Aerodrome& AerodromeStore::record(
    std::uint32_t id) const noexcept {
    return records_[id];
}

} // namespace aviation::geo
