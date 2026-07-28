// NavaidStore.cpp — parse + Quadtree-index navaids (Phase E)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Mirror of AerodromeStore (Phase 2). Same Quadtree pattern, same
// per-record AABB pad (~50 m), same visibleIds truncation to the
// per-frame cap. nearestInRadius mirrors the aerodrome version for
// the JNI tap path.

#include "geo/NavaidStore.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "parser/NavaidParser.hpp"

namespace aviation::geo {

bool NavaidStore::loadFromText(const std::string& csv) noexcept {
    const auto parsed = aviation::parser::NavaidParser::parseString(csv);
    return loadFromRecords(parsed);
}

bool NavaidStore::loadFromRecords(
    const std::vector<aviation::parser::Navaid>& parsed) noexcept {
    if (parsed.empty()) return false;

    records_.clear();
    records_.reserve(parsed.size());
    index_.reset(); // re-init root after clear so inserts work

    constexpr double kPad = 0.0005; // ~50 m at equator; matches AerodromeStore
    for (std::uint32_t i = 0; i < parsed.size(); ++i) {
        const auto& n = parsed[static_cast<std::size_t>(i)];
        const aviation::geometry::Bounds<double> b{
            n.latDD - kPad, n.latDD + kPad,
            n.lonDD - kPad, n.lonDD + kPad
        };
        if (!index_.insert(b, i)) continue;
        records_.push_back(n);
    }
    return !records_.empty();
}

void NavaidStore::close() noexcept {
    records_.clear();
    index_.reset();
}

void NavaidStore::setTypeFilter(std::uint32_t mask) noexcept {
    typeFilter_.store(mask, std::memory_order_relaxed);
}

std::uint32_t NavaidStore::typeFilter() const noexcept {
    return typeFilter_.load(std::memory_order_relaxed);
}

// Map a navaid type string to a single bit in the per-type mask.
// Bit order matches the Java Filter panel: 0 = VOR, 1 = VOR-DME,
// 2 = DME, 3 = NDB, 4 = TACAN, 5 = other. The type field is from
// OFMX — examples in the FA region: "VOR", "VOR-DME", "DME",
// "NDB", "TACAN". We do an exact (trimmed) match first, then a
// substring fallback so unusual type spellings still bucket.
namespace {
std::uint32_t navaidTypeBit(const char type[8]) noexcept {
    // Build a small local std::string we can substring-search.
    std::string s;
    for (int i = 0; i < 8 && type[i] != '\0'; ++i) s.push_back(type[i]);
    auto has = [&](const char* k) {
        return s.find(k) != std::string::npos;
    };
    // Order matters: "VOR-DME" must be tested before "VOR" / "DME"
    // so a facility with the combined type doesn't fall into the
    // single-type bucket.
    if (has("VOR-DME") || has("VORDME")) return 1u << 1;
    if (has("VOR"))    return 1u << 0;
    if (has("DME"))    return 1u << 2;
    if (has("NDB"))    return 1u << 3;
    if (has("TACAN"))  return 1u << 4;
    return 1u << 5; // other
}
} // namespace

void NavaidStore::visibleIds(
    const aviation::geometry::Bounds<double>& range,
    std::vector<std::uint32_t>& out) const noexcept {
    out.clear();
    out.reserve(kMaxVisibleNavaids);
    std::vector<std::uint32_t> raw;
    raw.reserve(kMaxVisibleNavaids);
    index_.query(range, raw);
    // Per-type filter — see ObstacleStore::visibleIds for the
    // all-on short-circuit rationale.
    const std::uint32_t mask = typeFilter_.load(std::memory_order_relaxed);
    const bool allOn = (mask == 0xFFFFFFFFu);
    if (allOn) {
        out = std::move(raw);
    } else {
        for (std::uint32_t id : raw) {
            if (id >= records_.size()) continue;
            const std::uint32_t bit = navaidTypeBit(records_[id].type);
            if ((mask & bit) != 0u) out.push_back(id);
            if (out.size() >= kMaxVisibleNavaids) break;
        }
    }
    if (out.size() > kMaxVisibleNavaids) {
        out.resize(kMaxVisibleNavaids);
    }
}

std::size_t NavaidStore::nearestInRadius(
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

const aviation::parser::Navaid& NavaidStore::record(
    std::uint32_t id) const noexcept {
    return records_[id];
}

} // namespace aviation::geo
