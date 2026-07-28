// OpenAirParser.cpp — implementation (M3 / Step 3)
//
// Satisfies: V-FR-02
//
// OpenAir tokens recognized:
//   AC <class>             — record header, starts a new Airspace
//   AN <name>              — name (one logical line)
//   AH <height><unit>      — ceiling (e.g. "AH 1000agl", "AH FL050")
//   AL <height><unit>      — floor
//   DP <lat>:<min>:<sec> <hem> <lon>:<min>:<sec> <hem>  — polygon vertex
//
// Latitude / longitude extraction is the heart of the parser. Two
// formats appear in the wild:
//   "DP 26:47:19 S 15:07:30 E"
//   "DP S26:47:19 E15:07:30"
// We isolate the three coordinate numbers before the hemisphere marker
// to avoid the "string truncation bug" called out in build_plan §3
// Step 3. The same logic handles both forms because we always scan for
// the hemisphere letter in the trailing token after the digits.

#include "parser/OpenAirParser.hpp"

#if defined(AVIATION_HOST_BUILD)
#include "test_helpers.hpp"
#endif
#if !defined(AVIATION_HOST_BUILD)
#include <android/log.h>
#endif

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace aviation::parser {

namespace {

// "DA:DB:DC HEM" → signed decimal degrees.
bool dmsToDecimal(int deg, int min, int sec, char hem,
                  double /*positiveValue*/, double& out) noexcept {
    if (deg < 0 || min < 0 || min >= 60 || sec < 0 || sec >= 60) return false;
    double v = static_cast<double>(deg)
             + static_cast<double>(min) / 60.0
             + static_cast<double>(sec) / 3600.0;
    switch (hem) {
        case 'N': case 'E': case 'n': case 'e': out =  v; return true;
        case 'S': case 'W': case 's': case 'w': out = -v; return true;
        default: return false;
    }
}

// Parse one coordinate pair starting at `start`. Both forms supported:
//   "26:47:19 S 15:07:30 E"
//   "S26:47:19 E15:07:30"
// Returns true on success.
bool parseCoord(const std::string& s, std::size_t start, double& lat, double& lon) noexcept {
    constexpr int kMaxRun = 64;
    if (start >= s.size()) return false;

    int values[6] = {0,0,0,0,0,0};
    int  vIdx       = 0;
    char latHem     = '\0';
    char lonHem     = '\0';
    int  num        = 0;
    bool inNum      = false;
    bool haveDigits = false;

    std::size_t i = start;
    int run = 0;
    while (i < s.size() && run < kMaxRun) {
        const char c = s[i];
        if (c >= '0' && c <= '9') {
            num = num * 10 + (c - '0');
            inNum = true;
            haveDigits = true;
        } else if (c == ':') {
            if (!inNum) return false;
            if (vIdx >= 6) return false;
            values[vIdx++] = num;
            num = 0; inNum = false;
        } else if (c == 'N' || c == 'S' || c == 'E' || c == 'W'
                || c == 'n' || c == 's' || c == 'e' || c == 'w') {
            if (!haveDigits) {
                // Hemisphere arrived before any digits for this coord:
                //   "DP S26:08:21 ..." → vIdx==0 → lat hemisphere prefix
                //   "DP 26:08:21 S ..." → vIdx==3 → lat hemisphere (we
                //                         just finished lat d/m/s)
                //   "DP 26:08:21 S 028:14:46 E" → vIdx==6 → lon hemisphere
                //                                 (just finished lon)
                if      (vIdx == 0) latHem = static_cast<char>(std::toupper(c));
                else if (vIdx == 3) latHem = static_cast<char>(std::toupper(c));
                else if (vIdx == 6) lonHem = static_cast<char>(std::toupper(c));
                else return false;
                ++i; ++run; continue;
            }
            if (vIdx >= 6) return false;
            values[vIdx++] = num;
            num = 0; inNum = false;
            // Hemisphere terminates the *current* coord's digits.
            // If we're still inside the lat triplet (vIdx <= 3 after the
            // bump above), this hemisphere closes lat. Otherwise it
            // closes lon.
            const char h = static_cast<char>(std::toupper(c));
            if (vIdx <= 3) {
                if (latHem != '\0') return false; // duplicate lat hemisphere
                latHem = h;
            } else {
                if (lonHem != '\0') return false; // duplicate lon hemisphere
                lonHem = h;
            }
            haveDigits = false;
        } else if (c == ' ' || c == '\t') {
            if (inNum) {
                if (vIdx >= 6) return false;
                values[vIdx++] = num;
                num = 0; inNum = false;
                haveDigits = false;
            }
            if (latHem != '\0' && lonHem != '\0') break;
        } else {
            break;
        }
        ++i; ++run;
    }
    if (inNum) {
        if (vIdx >= 6) return false;
        values[vIdx++] = num;
    }
    if (vIdx != 6) return false;
    if (latHem == '\0' || lonHem == '\0') return false;

    // Hemisphere order: lat first (N/S), lon second (E/W).
    if (!((latHem == 'N' || latHem == 'S') && (lonHem == 'E' || lonHem == 'W'))) {
        if ((latHem == 'E' || latHem == 'W') && (lonHem == 'N' || lonHem == 'S')) {
            std::swap(latHem, lonHem);
            for (int k = 0; k < 3; ++k) std::swap(values[k], values[k + 3]);
        } else {
            return false;
        }
    }

    double latOut, lonOut;
    if (!dmsToDecimal(values[0], values[1], values[2], latHem, 0.0, latOut)) return false;
    if (!dmsToDecimal(values[3], values[4], values[5], lonHem, 0.0, lonOut)) return false;
    lat = latOut;
    lon = lonOut;
    return true;
}

void trim(std::string& s) noexcept {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    s = s.substr(a, b - a);
}

// "<num>agl" / "<num>amsl" / "FLnnn" / "UNL" / "GND" → metres.
double parseHeight(const std::string& tok) noexcept {
    if (tok.empty()) return 0.0;
    char* endp = nullptr;
    const double n = std::strtod(tok.c_str(), &endp);
    if (endp != tok.c_str()) {
        std::string rest = (endp != nullptr) ? std::string(endp) : std::string();
        for (auto& c : rest) c = static_cast<char>(std::tolower(c));
        if (rest == "ft") return n * 0.3048;
        if (rest == "m" || rest == "agl" || rest == "amsl" || rest.empty()) return n;
        return n;
    }
    if (tok.size() >= 2 && (tok[0] == 'F' || tok[0] == 'f')
                       && (tok[1] == 'L' || tok[1] == 'l')) {
        const double fl = std::strtod(tok.c_str() + 2, &endp);
        if (endp != tok.c_str() + 2) return fl * 100.0 * 0.3048;
    }
    std::string upper;
    upper.reserve(tok.size());
    for (char c : tok) upper.push_back(static_cast<char>(std::toupper(c)));
    if (upper == "UNL" || upper == "UNLIMITED") return 99999.0;
    if (upper == "GND" || upper == "SFC")      return 0.0;
    return 0.0;
}

} // namespace

std::vector<Airspace> OpenAirParser::parseString(const std::string& text) noexcept {
    std::vector<Airspace> out;
    out.reserve(256);
    Airspace cur;

    std::string line;
    line.reserve(kLineBufBytes);
    std::size_t pos = 0;

    // DEBUG: log first 80 chars to diagnose empty-parse issues
    __android_log_print(ANDROID_LOG_INFO, "OpenAirParser",
                        "parseString ENTRY: %zu bytes, first 80: '%.*s'",
                        text.size(), 80, text.data());

    // Bounded by text.size() and kMaxAirspaces (DO-178C §3.2). The
    // `pos < text.size()` guard avoids an infinite loop when the
    // input string is empty or ends without a trailing '\n' (a
    // common case for hand-rolled snippets).
    while (pos < text.size() && out.size() < kMaxAirspaces) {
        const std::size_t eol = text.find('\n', pos);
        const std::size_t end = (eol == std::string::npos) ? text.size() : eol;
        line.assign(text, pos, end - pos);
        trim(line);
        pos = (eol == std::string::npos) ? text.size() : eol + 1;
        if (line.empty()) continue;
        if (line[0] == '*' || line[0] == '#') continue;
        if (line.size() < 2) continue;
        const char t0 = line[0];
        const char t1 = line[1];
        if (t0 == 'A' && t1 == 'C') {
            if (!cur.name.empty() || cur.classCode != '\0') {
                if (out.size() < kMaxAirspaces) out.push_back(std::move(cur));
            }
            cur = Airspace{};
            if (line.size() >= 3) cur.classCode = line[3];
        } else if (t0 == 'A' && t1 == 'N') {
            cur.name = line.substr(2);
            trim(cur.name);
        } else if (t0 == 'A' && t1 == 'H') {
            std::string h = line.substr(2);
            trim(h);
            cur.ceilingM = parseHeight(h);
        } else if (t0 == 'A' && t1 == 'L') {
            std::string h = line.substr(2);
            trim(h);
            cur.floorM = parseHeight(h);
        } else if (t0 == 'D' && t1 == 'P') {
            if (cur.polygon.size() < kMaxAirspaceVertices) {
                double lat = 0.0, lon = 0.0;
                if (parseCoord(line, 2, lat, lon)) {
                    cur.polygon.push_back({lat, lon});
                }
            }
        }
        // Other tokens (AT, AF, AG, V X=, SP, SB, DA, DB, DC) — ignored.
    }
    if (!cur.name.empty() || cur.classCode != '\0') {
        if (out.size() < kMaxAirspaces) out.push_back(std::move(cur));
    }

    __android_log_print(ANDROID_LOG_INFO, "OpenAirParser",
                        "parseString EXIT: %zu airspaces parsed", out.size());
    return out;
}

std::vector<Airspace> OpenAirParser::parseFile(const std::string& path) noexcept {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseString(ss.str());
}

} // namespace aviation::parser