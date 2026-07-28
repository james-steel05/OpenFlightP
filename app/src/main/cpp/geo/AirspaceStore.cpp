// AirspaceStore.cpp — parse + tessellate + Quadtree-index airspaces (Step 9)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)
//
// Step 9 / Task 6 — split the load() path so the JNI layer can hand the
// store a pre-read text payload (via AAssetManager) and bypass file I/O
// entirely. `load(path)` now delegates to `loadFromText(text)` after
// reading the file with std::ifstream; both end up in the same
// parse-and-index routine.

#include "geo/AirspaceStore.hpp"

#if defined(AVIATION_HOST_BUILD)
#include "test_helpers.hpp"
#endif
#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#endif

#include <cstdio>
#include <fstream>
#include <sstream>
#include <utility>

#include "geometry/Tessellator.hpp"
#include "parser/OpenAirParser.hpp"

namespace aviation::geo {

namespace {

// Compute the bbox (lat/lon min/max) of an Airspace polygon.
aviation::geometry::Bounds<double> computeBbox(const aviation::parser::Airspace& a) noexcept {
    aviation::geometry::Bounds<double> b{+90.0, -90.0, +180.0, -180.0};
    for (const auto& v : a.polygon) {
        if (v.lat < b.minLat) b.minLat = v.lat;
        if (v.lat > b.maxLat) b.maxLat = v.lat;
        if (v.lon < b.minLon) b.minLon = v.lon;
        if (v.lon > b.maxLon) b.maxLon = v.lon;
    }
    return b;
}

// Parse + index an in-memory OpenAIR text payload. Shared by
// load(path) (after file read) and loadFromText(text) (direct from
// JNI). Returns true on non-empty parse; closes the previous dataset
// before re-indexing so a re-load on a populated store works.
bool parseAndIndex(const std::string& text,
                   std::vector<AirspaceRecord>& records,
                   aviation::geometry::Quadtree& index,
                   std::size_t& sizeOut) noexcept {
    const auto parsed = aviation::parser::OpenAirParser::parseString(text);
    __android_log_print(ANDROID_LOG_INFO, "AirspaceStore",
                        "parseAndIndex: parseString returned %zu records from %zu bytes",
                        parsed.size(), text.size());
    if (parsed.empty()) {
        __android_log_print(ANDROID_LOG_WARN, "AirspaceStore",
                            "parseAndIndex: parseString returned empty — "
                            "first 80 chars: '%.*s'",
                            80, text.data());
        return false;
    }

    records.clear();
    records.reserve(parsed.size());
    index.reset(); // re-init root after clear() so inserts work

    for (std::uint32_t i = 0; i < parsed.size(); ++i) {
        const auto& a = parsed[i];
        AirspaceRecord rec;
        rec.airspace = a;
        rec.indices  = aviation::geometry::Tessellator::triangulate(a);
        rec.bbox     = computeBbox(a);
        const auto id = static_cast<std::uint32_t>(records.size());
        records.push_back(std::move(rec));
        index.insert(records.back().bbox, id);
    }
    sizeOut = records.size();
    return true;
}

// Read an OpenAIR asset file from a regular filesystem path. Used by
// load(path); the NDK JNI path skips this entirely and calls
// loadFromText(text) directly with bytes from AAssetManager.
bool readFile(const std::string& path, std::string& out) noexcept {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return !out.empty();
}

} // namespace

// Preserved for host tests (airspace_overlap_test.cpp writes a snippet
// to a temp file and calls this) and a hypothetical user-imported
// OpenAIR file picker (out of scope for Step 9). The bundled-asset
// path on Android uses loadFromText() because std::ifstream cannot
// read APK assets — the JNI layer reads the asset via AAssetManager
// and hands the bytes to loadFromText() instead.
bool AirspaceStore::load(const std::string& path) noexcept {
    close();
    std::string text;
    if (!readFile(path, text)) return false;
    return parseAndIndex(text, records_, index_, size_);
}

bool AirspaceStore::loadFromText(const std::string& text) noexcept {
    close();
    return parseAndIndex(text, records_, index_, size_);
}

void AirspaceStore::close() noexcept {
    records_.clear();
    index_.clear();
    size_ = 0;
}

void AirspaceStore::visibleIds(const aviation::geometry::Bounds<double>& range,
                               std::vector<std::uint32_t>& out) const noexcept {
    out.clear();
    index_.query(range, out);
    if (out.size() > kMaxVisibleIds) out.resize(kMaxVisibleIds);
}

const AirspaceRecord& AirspaceStore::record(std::uint32_t id) const noexcept {
    return records_[id];
}

} // namespace aviation::geo