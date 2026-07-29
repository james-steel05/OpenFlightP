# OpenFlightP

An Android aviation moving-map app written in C++/OpenGL ES 3.0 with a
Java/Kotlin activity shell. It overlays aeronautical data — airspaces,
obstacles, aerodromes, helistops, navaids, flight plans — on top of an
MBTiles slippy-map basemap, with ownship tracking driven by the device
GPS. The renderer is a hand-rolled GL ES 3.0 pipeline; no third-party
graphics dependencies.

The project is a personal build. Expect rough edges, a small dataset,
and a few "known issues" called out below.

## Features

- **Slippy-map basemap** — raster MBTiles tiles streamed into a
  bounded tile cache; client-side vertex buffers, no VBO upload
  thrash. (See `core/Engine.cpp`, `geo/TileRenderer.cpp`.)
- **Airspace overlay** — OpenAir-format class-coded polygons
  (A/B/C/D/R/P/Q/G/TMA/W) rendered as translucent fills with solid
  outlines. Miter-joined outer/inner ring with bevel clamp to keep
  stroke weight uniform across straight edges and curves.
- **Obstacle overlay** — type-coded obstacles (tower, monopole,
  wind turbine, mast, antenna, pole, chimney, building, pylon)
  with elevation labels at zoom ≥ 15.
- **Aerodrome & helistop overlay** — ICAO-coded with cardinal-tick
  circles; square shape distinguishes helistops from aerodromes.
- **Navaid overlay** — VOR / VOR-DME / DME / NDB / TACAN with
  compass-rose icons and ident labels.
- **Ownship** — ownship icon driven by device GPS; altitude, track,
  and speed drawn from sensor fusion.
- **Side panels** — Key (legend), Filter, Alerts (popups), Download
  (data fetcher), and Flight Plan List panels as right-edge
  drawers.
- **Alerts** — proximity alerts to airspaces and obstacles (see
  `docs/superpowers/plans/2026-07-26-alerts.md`).

## Build

Android Studio with the NDK side-by-side. The C++ side uses CMake
under `app/`; the Java side is a standard Gradle project.

```bash
# from repo root
./gradlew :app:assembleDebug
```

Open the project in Android Studio and let it sync — the bundled
Gradle wrapper and CMakeLists pick up the host dependencies
automatically. Target API is in `app/build.gradle.kts` / equivalent.

The host-side test harness compiles a subset of the C++ with
`-DAVIATION_HOST_BUILD=1` so the camera projection, bbox queries,
colour tables, and parser logic can be exercised without an EGL
context. See **Testing** below.

## Testing

Host-only C++ tests live under `app/src/test/cpp/` and run via a
standalone CMake project (host g++ on Windows is configured; see
`docs/`). They cover:

- Camera projection (`camera_projection_test`)
- Visible bounding-box queries (`camera_visible_bbox_test`)
- Airspace class-code colour table (`airspace_color_test`)
- OpenAir parser (`openair_parse_test`)
- Navaid parser & store (`navaid_parser_test`, `navaid_store_test`)
- Aerodrome store & nearest-neighbour lookup
  (`aerodrome_store_test`, `aerodrome_nearest_test`)
- Obstacle asset parse (`obstacle_real_asset_parse_test`)
- Ownship icon atlas / SDF glyph atlas loaders
  (`ownship_icon_real_asset_test`, `sdf_atlas_loader_test`)
- Tile URL flip and tile alignment (`tile_provider_url_flip_test`,
  `tile_alignment_test`)

Build:

```bash
cd app/src/test/cpp
cmake -S . -B build -G "MinGW Makefiles"   # or Ninja on POSIX
cmake --build build
ctest --test-dir build
```

Java-side parser test in `app/src/test/java/`.

## Project layout

```
app/src/main/
  cpp/
    core/       Engine, Renderer, ShaderProgram, VertexBuffer,
                OwnshipTracker, RenderContext
    geo/        Camera, all *Renderer + *Store pairs, tile cache,
                tile fetch queue/worker, PNG/SDF decoders
  java/com/openflightp/
    MainActivity.java
    ui/         MapRenderer, side panels, alerts, downloads,
                flight plan list
  res/          layouts, themes, icons (adaptive + legacy)
  assets/       ownship_icon.png, *.mbtiles bundled tiles
docs/
  superpowers/  design notes, plans, and progress
```

## Data sources

Aeronautical data is loaded from CSVs and OpenAir-format text in the
`Mil Flight Mission Planner/` directory (kept on disk, not in source
control — see `.gitignore`). The aerodrome/helistop directory CSV
*is* committed because it's small and useful for offline testing.

Voluminous datasets intentionally NOT in this repo:
- NASADEM HGT (terrain elevation, multi-GB)
- OFMX feature aerodromes
- OpenAir airspaces
- MBTiles basemaps

## Known issues

- **First-run airspace fill**: on a fresh install the airspace
  overlay renders "white outline, no fill" once. From the second
  launch onwards it's correct. Mitigated in
  `MainActivity.onRequestPermissionsResult` by tearing down GL and
  calling `recreate()` once on first permission grant. Root cause
  in the C++ init path is unresolved.
- **Outline thickness**: miter joins on the airspace outline clamp
  at 1.1× the half-width so curves and straight edges render at
  visually similar weights. Sharp corners bevel slightly.

## License

Personal project. No license declared — treat as all-rights-reserved
unless the owner (james-steel05) specifies otherwise.