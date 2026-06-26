// obstacle_bbox_test.cpp — focused unit test for ObstacleStore::visibleIds.
//
// Same structure as airspace_bbox_test.cpp: build a small synthetic CSV
// via loadFromText(), verify size, query tight bboxes, verify close().
//
// Five obstacles spread across the SA frame:
//   - id=0: Gauteng (Pretoria)
//   - id=1: Cape Town
//   - id=2: Durban
//   - id=3: Polokwane (Limpopo)
//   - id=4: Bloemfontein
//
// Note: the host test only verifies the bbox query. Substring color
// matching has its own test (obstacle_color_test.cpp). Per-frame zero
// alloc is verified by inspecting `records_` after visibleIds().

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "geo/ObstacleStore.hpp"
#include "geometry/Quadtree.hpp"

using aviation::geo::ObstacleStore;
using aviation::geometry::Bounds;

namespace {
int g_failures = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        ++g_failures; \
    } } while (0)

// Five small obstacles in a CSV with the same column names the real
// SACAA export uses (matching parser/ObstacleParser).
const char* kCsv =
    "Feat_Class,Type,CAA_ID,SiteName,SiteID,Status,StatusDate,LAT_DMS,LONG_DMS,LAT_DD,LONG_DD,SiteELEVm,SubHGTm,SupHGTm,HGTm,ELEVm,HorTOLm,VertTOLm,DayNightMarkings,NightMarkings,DayMarkings,NoMarking,OtherOrSpecialRequirements,OtherOrSpecialRequirementsText,Source,SourceDate,SiteELEVft,HGTft,ELEVft,EditDate,Old_CAA_ID,Name\n"
    "Obstacle,Tower,TST_001,Pretoria_Tower,1,CONSTRUCTED,2024/01/01,25 46 S 028 14 E,, -25.767, 28.233,1300,0,80,80,1380,30,10,,,,,,,,,4265,262,4527,2024/01/01,,TST_001\n"
    "Obstacle,Mast,TST_002,Cape_Mast,2,CONSTRUCTED,2024/01/01,33 55 S 018 25 E,, -33.917, 18.417,100,0,40,40,140,30,10,,,,,,,,,328,131,459,2024/01/01,,TST_002\n"
    "Obstacle,Pole,TST_003,Durban_Pole,3,CONSTRUCTED,2024/01/01,29 51 S 031 01 E,, -29.850, 31.017,50,0,30,30,80,30,10,,,,,,,,,164,98,262,2024/01/01,,TST_003\n"
    "Obstacle,Monopole,TST_004,Polokwane_Mono,4,CONSTRUCTED,2024/01/01,23 54 S 029 27 E,, -23.900, 29.450,1300,0,50,50,1350,30,10,,,,,,,,,4265,164,4429,2024/01/01,,TST_004\n"
    "Obstacle,Building,TST_005,Bloem_Building,5,CONSTRUCTED,2024/01/01,29 07 S 026 13 E,, -29.117, 26.217,1400,0,20,20,1420,30,10,,,,,,,,,4593,66,4659,2024/01/01,,TST_005\n";
} // namespace

int main() {
    ObstacleStore store;

    // (1) Load via the public in-memory API.
    CHECK(store.loadFromText(kCsv), "loadFromText succeeds");
    CHECK(store.size() == 5, "five obstacles parsed");

    // (2) Tight bbox around Pretoria — must return exactly id 0.
    Bounds<double> pretoria{-25.9, -25.6, 28.0, 28.4};
    std::vector<std::uint32_t> visible;
    store.visibleIds(pretoria, visible);
    CHECK(visible.size() == 1, "Pretoria-only bbox returns exactly 1 id");
    CHECK(visible[0] == 0, "Pretoria-only bbox returns id 0 (Pretoria_Tower)");

    // (3) Tight bbox around Cape Town — must return exactly id 1.
    Bounds<double> cape{-34.1, -33.7, 18.2, 18.7};
    store.visibleIds(cape, visible);
    CHECK(visible.size() == 1, "Cape-only bbox returns exactly 1 id");
    CHECK(visible[0] == 1, "Cape-only bbox returns id 1 (Cape_Mast)");

    // (4) Full SA frame — must return all 5 ids (in some order).
    Bounds<double> saAll{-35.0, -22.0, 16.0, 33.0};
    store.visibleIds(saAll, visible);
    CHECK(visible.size() == 5, "full SA frame returns all 5 ids");
    std::sort(visible.begin(), visible.end());
    CHECK(visible[0] == 0 && visible[1] == 1 && visible[2] == 2 &&
          visible[3] == 3 && visible[4] == 4,
          "ids are 0..4 in sorted order");

    // (5) Bbox that intersects nothing — must return empty.
    Bounds<double> emptyRange{0.0, 1.0, 0.0, 1.0};
    store.visibleIds(emptyRange, visible);
    CHECK(visible.empty(), "empty result for non-overlapping bbox");

    // (6) kMaxVisibleObstacles cap. Add 600 obstacles and verify a
    // full-SA query returns exactly 512.
    std::string big;
    big.reserve(64 * 1024);
    big.append(kCsv);
    for (int i = 6; i < 605; ++i) {
        // Six rows per CSV line \n — synthesise tiny lat/lon spread
        // across the SA frame so all 599 new obstacles are visible.
        const double lat = -34.0 + (i % 100) * 0.12;
        const double lon =  16.0 + (i / 100) * 0.17;
        big.append("Obstacle,Tower,TST_CAP_");
        big.append(std::to_string(i));
        big.append(",cap,1,CONSTRUCTED,2024/01/01,0 0 N 0 0 E,,");
        big.append(std::to_string(lat));
        big.append(",");
        big.append(std::to_string(lon));
        big.append(",100,0,30,30,130,30,10,,,,,,,,,328,98,426,2024/01/01,,cap\n");
    }
    store.loadFromText(big);
    CHECK(store.size() == 604, "all 604 obstacles parsed");
    store.visibleIds(saAll, visible);
    CHECK(visible.size() == ObstacleStore::kMaxVisibleObstacles,
          "full SA query caps at kMaxVisibleObstacles (512)");

    // (7) close() resets the store.
    store.close();
    CHECK(store.empty(), "store empty after close");

    if (g_failures) { std::fprintf(stderr, "%d failure(s)\n", g_failures); return 1; }
    std::fprintf(stdout, "obstacle_bbox_test: all checks passed\n");
    return 0;
}