// AirspaceStore.cpp — parse + tessellate + Quadtree-index airspaces (Step 9)
//
// Satisfies: requirements_spec.md §3.1 (Pre-allocation Strategy)

#include "geo/AirspaceStore.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <utility>

#include "geometry/Tessellator.hpp"
#include "parser/OpenAirParser.hpp"

#if !defined(AVIATION_HOST_BUILD)
#include <android/asset_manager.h>
#endif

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

// Read an OpenAIR asset file. Host build: use std::ifstream. NDK build:
// use AAssetManager (the JNI layer resolves the asset path before
// calling load()). For the host build the path is a regular filesystem
// path; for the NDK build (Task 6 wires the JNI method) the path is
// the absolute path the asset extractor writes before load() is called.
bool readFile(const std::string& path, std::string& out) noexcept {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return !out.empty();
}

} // namespace

bool AirspaceStore::load(const std::string& path) noexcept {
    close();
    std::string text;
    if (!readFile(path, text)) return false;

    const auto parsed = aviation::parser::OpenAirParser::parseString(text);
    if (parsed.empty()) return false;

    records_.reserve(parsed.size());
    index_.reset(); // re-init root after close() so inserts work

    for (std::uint32_t i = 0; i < parsed.size(); ++i) {
        const auto& a = parsed[i];
        AirspaceRecord rec;
        rec.airspace = a;
        rec.indices  = aviation::geometry::Tessellator::trianguate(a);
        rec.bbox     = computeBbox(a);
        const auto id = static_cast<std::uint32_t>(records_.size());
        records_.push_back(std::move(rec));
        index_.insert(records_.back().bbox, id);
    }
    size_ = records_.size();
    return true;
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