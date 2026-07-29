# OpenFlightP

> **Designed primarily for tablet use.** The layout assumes a landscape
> screen large enough to keep the map area usable while several
> on-screen controls and side-drawer panels are visible. The app will
> install and run on a phone, but the side panels, alerts stack, and
> map controls compete for a small screen and the experience is
> cramped. A 7"+ tablet is the recommended form factor.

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

## Install a pre-built APK

If you just want to run the app on a tablet without setting up a
build environment, ask the project owner (`james-steel05`) for the
latest `app-debug.apk` file (WhatsApp, email, Google Drive, etc.).
On the tablet:

1. Save the `.apk` to the device (e.g. via the email attachment or
   the Drive app).
2. Open the file from the tablet's Files / Downloads app.
3. Android will prompt "Install unknown app" — tap Settings, allow
   installs from the source you used, return, and tap Install.

The APK is signed with the Android debug keystore so any device can
install it without additional certificates. It is **not** published
on the Play Store or any other public app store; distribution is
deliberately one-to-one so the default OpenStreetMap tile URL stays
within the OSMF Tile Usage Policy's personal-use envelope.

## Build from source

Android Studio with the NDK side-by-side. The C++ side uses CMake
under `app/`; the Java side is a standard Gradle project.

```bash
# from repo root
./gradlew :app:assembleDebug
```

The resulting APK lands at
`app/build/outputs/apk/debug/app-debug.apk`.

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
  assets/       ZA-airspaces.txt, ZA-obstacles.csv, ZA-aerodromes.csv,
                ZA-navaids.csv, ownship_icon.png, sdf_atlas.bin,
                *.mbtiles bundled tiles (downloaded at runtime)
docs/
  manual/       end-user manual (see docs/manual/user-manual.md)
  superpowers/  design notes, plans, and progress
```

For end-user instructions on installing, using, and troubleshooting the
app, see **[`docs/manual/user-manual.md`](docs/manual/user-manual.md)**.

## Data sources

All aeronautical data the app uses at runtime is **bundled in the APK**
under `app/src/main/assets/`. The C++ / Java sides never read from any
external directory on disk; they call `AAssetManager_open()` against
the APK asset table.

| Asset | Source | Notes |
|-------|--------|-------|
| `ZA-airspaces.txt` | OpenFlightMaps OFMX (open-flightmaps.org), FA region | OFMX `ofmx editor v1.0.62 (build 338)`, exported 14/06/2026; Open Data Commons licence |
| `ZA-obstacles.csv` | SACAA (South African Civil Aviation Authority) obstacle export | 39,942 records; no explicit licence — see "Map data" panel in app |
| `ZA-aerodromes.csv` | OpenFlightMaps OFMX, FA region | Derived via `app/scripts/ofmx_to_csv.py`; Open Data Commons licence |
| `ZA-navaids.csv` | OpenFlightMaps OFMX, FA region | Derived via `app/scripts/navaid_to_csv.py`; Open Data Commons licence |
| `ownship_icon.png` | First-party (drawn by the project owner) | 256×256 RGBA airplane silhouette |
| `sdf_atlas.bin` | First-party, generated at build prep | 256×256 RGBA8 SDF for the hand-rolled 5×7 font (`app/scripts/sdf_atlas_gen.py`) |

**Nothing reaches into the local filesystem at runtime.** The
`Mil Flight Mission Planner/` directory referenced by some older
design notes is the on-disk workspace where the original raw OPMX /
OpenAir / SOF / NASADEM downloads lived; that directory is gitignored
and is not read by the engine, the JNI bridge, or any build step. It
is only consulted by the offline conversion scripts (`ofmx_to_csv.py`,
`navaid_to_csv.py`) when the user explicitly chooses to refresh the
bundled CSVs from a fresh OpenFlightMaps snapshot — and even then,
the scripts require the caller to pass `--opmx <path>` explicitly.

Voluminous datasets intentionally NOT in this repo:
- NASADEM HGT (terrain elevation, multi-GB)
- Raw OFMX / OpenAir / SOF downloads (the upstream from which the
  bundled assets were derived)
- MBTiles basemaps (downloaded at runtime via the regional downloader)

### Map basemap

The default basemap raster source is OpenStreetMap (`tile.openstreetmap.org`),
subject to the OSMF Tile Usage Policy — fine for personal / hobby use,
NOT licensed for commercial production. For commercial deployment, swap
the URL in `TileProvider.cpp` and `RegionalDownloader.cpp` to a
self-hosted tile server or a paid provider (Mapbox, Stadia, Thunderforest,
MapTiler, etc.).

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

MIT — see [`LICENSE`](LICENSE) for the full text.

**What this means in practice:**

- You can use this code in personal, commercial, open-source, or
  proprietary products without restriction.
- You can modify it, redistribute it, and sell it.
- The copyright notice + permission notice in `LICENSE` must travel
  with any copy or substantial portion of the source. (For binary
  distributions, ship `LICENSE` alongside the binary — most apps
  bundle it in an in-app "Open Source Licences" page.)
- No patent grant, no copyleft, no source-disclosure obligation.

**Attribution:** If this project is used in a product or service, an
attribution to OpenFlightP in the product's or service's About /
Credits / Acknowledgements screen is **appreciated but not required**.
The "OpenFlightP" name is not a registered trademark; you're free to
use it in product credits.

**Data attribution is a separate matter.** The bundled aeronautical
datasets (airspaces, obstacles, aerodromes, navaids) come from
third-party sources (OpenFlightMaps / openAIP, SACAA) under their own
licences — those obligations still apply. See the in-app **Map Data**
panel or the table in §Data sources above.