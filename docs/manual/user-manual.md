# OpenFlightP — User Manual

*A complete guide to every control, gesture, side-drawer, and feature in OpenFlightP.*

---

## 1. What this app is

OpenFlightP is an aviation moving-map for Android tablets. It overlays aeronautical data — airspaces, obstacles, aerodromes, helistops, and navaids — on top of a slippy-map basemap, with your own aircraft position tracked via the device GPS. Built for **pilots operating in South Africa**, designed primarily for **tablet use** (a 7"+ tablet is the recommended form factor; the layout is cramped on a phone).

This is **not a certified navigation device**. It is a situational-awareness aid. Always cross-check against current official charts and NOTAMs.

---

## 2. Installing and starting up

### Install on a tablet

1. Get the latest `app-debug.apk` from the project owner (see the README for the contact channel).
2. Transfer the file to your tablet — email attachment, Google Drive, WhatsApp, USB cable, anything works.
3. Open the file from your tablet's Files / Downloads app.
4. Android will pop up **"Install unknown app"**. Tap **Settings**, toggle **Allow from this source**, return, then tap **Install**.
5. Open the app from the launcher.

### What happens on first launch

The app asks for two permissions the first time:

- **Location (precise)** — needed to draw the ownship icon and to use Follow mode. Without this, the app still works, but your aircraft position is unknown and the Follow button is greyed out.
- **Internet** — auto-granted, needed to download map tiles.

After permissions, the map opens at a default South-African position centred on the Karoo (`-30.5595, 22.9375` at zoom 12). On the first permission grant the app rebuilds the airspace layer once (this is automatic, you'll see the screen flicker briefly).

### Subsequent launches

The app remembers your last camera position, ownship pose, follow mode, and orientation mode across launches (via `SharedPreferences`). Open the app and you're back where you left off.

---

## 3. The map and how to move around

The entire screen is the map. Above it sit a few HUD controls; opening a side-drawer slides a panel in from the right edge.

### Gestures

| Gesture | Action |
|---------|--------|
| **One-finger drag** | Pan the map |
| **Two-finger pinch / spread** | Zoom in / out (centred on the viewport) |
| **Single tap on a marker** | Inspect the aerodrome / navaid under your finger (a card pops up at the bottom-left of the screen) |
| **Long-press on the map** *(only when the Flight Plan editor is open)* | Drop a Start / Waypoint / End point |

**Gestures that are not supported:** double-tap-to-zoom, two-finger rotate, two-finger tilt, fling, double-tap-to-zoom-out. The view is always top-down (no pitch).

### Zoom range

Zoom is bounded between **5** (country-level) and **15** (per-tile detail). Obstacle labels (elevation + height) become visible at zoom **≥ 15**.

### Tap-to-inspect

Tapping an **aerodrome** or **helistop** marker (the blue tick-circle icons) shows a card with:
- Name (bold)
- ICAO code (light blue)
- Lat / Lon (monospaced)
- Type and elevation in feet

Tapping a **navaid** (VOR / VOR-DME / DME / NDB / TACAN compass-rose icon) shows a similar card with ident, frequency (e.g. `115.20 MHz` or `345 kHz`), and type. Navaids take priority over aerodromes if both are within the tap radius.

Tapping empty map hides the card.

### The top-right round button — the menu

Tapping the round ⊕ button in the top-right corner opens a popup menu with the side-drawers described in §5–§11 below.

---

## 4. The bottom-left controls

Two stacked buttons just below the status overlay:

### `[FOLLOW]` button

Three states:

| Label | Meaning | Tap does |
|-------|---------|----------|
| `[FREE]` | Free mode — the camera stays where you put it | Switches to Follow |
| `[FOLLOW]` | Follow mode — the camera tracks your ownship | Switches to Free |
| `[FOLLOW(noGPS)]` (greyed) | Location permission not granted | Disabled — tap does nothing |

In **Follow mode**, the camera re-centres on the ownship when the aircraft approaches a screen edge. Pan / zoom still work while following — you can look around — but the camera snaps back to the aircraft after a short delay. Follow-mode state persists across launches.

### `[NORTH↑]` / `[HDG↑]` button

Toggles between:

- **NorthUp** (`[NORTH↑]`) — top of the map is geographic north. The ownship icon rotates to show your heading.
- **HeadingUp** (`[HDG↑]`) — top of the map is the aircraft's reported heading. The ownship icon stays axis-aligned (nose up) and the world rotates.

Heading-up state persists across launches.

---

## 5. The status overlay

A small text block in the top-left, monospaced white on 50% black, refreshed every 100 ms. Shows the live state of the engine. Lines appear / disappear as data loads:

```
cam:  lat=-30.5595 lon=22.9375 zoom=12.00 vw=1200 vh=1812
air:  airspaces: 316 visible / 316 total
obst: obstacles: 42 visible / 39942 total
aero: aerodromes: 18 visible / 461 total
nav:  navaids: 12 visible / 53 total
fs:   frames=1234 totalMs=21000 lastMs=14 lastDtMs=16 allocCount=0
follow: Follow
orth:   NorthUp
own:    ownship: -30.5595, 22.9375  hd=120.0°  sp=22.5m/s  alt=4500.0ft
```

Lines that aren't relevant are hidden (no `obst:` line until the obstacle CSV has loaded; no `aero:` until the aerodromes have loaded, etc.).

---

## 6. The Map Key side-drawer

**Menu → Key**

A static colour-and-symbol legend. Sections in order:

- **Airspace** — one row per class (A, B, C, D, R, P, Q, G, TMA, W) with a swatch, the class name, and a short description ("Controlled — high-altitude", "Restricted — permission required", etc.).
- **Obstacles** — first an explainer row showing the label format (`1234(123)` = elevation MSL ft + height AGL ft, visible at zoom ≥ 15), then a row per obstacle type (Tower, Monopole, Wind, Mast, Antenna, Pole, Chimney, Building, Pylon) with a colour swatch and short description.
- **Aerodromes & Helistops** — the blue tick-circle marker.
- **Navaids** — VOR, VOR-DME, DME, NDB, TACAN (all share the dark-blue compass-rose glyph; differences are in the centre and label).
- **Ownship** — the white airplane icon.

Tap the ✕ or the dimmed area outside the panel to close it.

---

## 7. The Filter side-drawer

**Menu → Filter**

Per-layer and per-type on/off switches. Sections:

- **Airspace** — one master switch (all classes A/B/C/D/R/P/Q/G/T/W bundled together; there is no per-class toggle).
- **Obstacles** — master switch + nine sub-rows: Tower, Monopole, Wind, Mast, Antenna, Pole, Chimney, Building, Pylon. Toggling the master flips all nine.
- **Aerodromes** — master switch.
- **Helistops** — master switch.
- **Navaids** — master switch + five sub-rows: VOR, VOR-DME, DME, NDB, TACAN.
- **Ownship** — master switch (turning this off hides the aircraft icon but the GPS keeps tracking).

Default state on first launch is **everything on**. Filter state persists across launches.

---

## 8. The Alerts side-drawer

**Menu → Alerts**

Configures the proximity-alert system that fires RED / YELLOW cards on the bottom-right of the map when obstacles enter the forward cone.

Controls:

- **Show cone** switch — whether to draw the green forward-proximity triangle on the map (independent of whether alert cards fire).
- **Yellow at** stepper — altitude-clearance threshold (feet) above which an in-cone obstacle fires a YELLOW rather than a RED. Range 100–1000 ft, step 50, default 500.
- **Red at** stepper — altitude-clearance threshold for RED. Range 50–500 ft, step 50, default 100. Always held ≥ 50 ft below Yellow.

A reminder line: *"Cone: 30° half-angle · 5 nm forward. Severity uses obstacle MSL vs ownship MSL."*

Filter and cone-visible state persist across launches.

### Alert cards (bottom-right)

When an in-cone obstacle enters the warning thresholds, a card appears at the bottom-right of the screen:

```
┌────────────────────────────────────────┐
│ ⚠ Tower                       ↗ 1.2nm │
│ clearance 350ft                        │
└────────────────────────────────────────┘
```

- Left stripe: **red** for RED, **amber** for YELLOW.
- Title: obstacle type + distance (metres under 1 km, otherwise nautical miles) + 16-direction arrow showing where the obstacle is relative to your heading.
- Subtitle: clearance in feet (ownship altitude MSL minus obstacle MSL).

Up to 5 cards at a time; newer on top, older underneath at reduced opacity.

**Tap a card to dismiss it.** Dismissed obstacles won't re-fire until your ownship moves more than 0.5 nm or 5 minutes elapse (whichever comes first) — an anti-flap guard against the same obstacle flickering on every frame.

---

## 9. Downloads side-drawer

**Menu → Downloads**

Manage saved tile-region downloads for offline use.

### Create a new download region

1. Tap **`+ New download`** at the top of the list. The side-drawer closes and the map is left in view.
2. The map shows a **dashed blue rectangle** following your finger.
3. Drag from one corner to the opposite corner. The rectangle grows.
4. Lift your finger. The rectangle is converted to lat/lon (clamped to South Africa: lat `[-35, -22]`, lon `[16, 33]`), named `Download N`, zoom 7..11, saved to a file `region_<timestamp>.mbtiles`, and downloaded in the background. The dashed preview is replaced by a **solid green rectangle** showing the persistent active region.

You can pan / zoom the map while the rectangle is being drawn.

### Manage existing downloads

The list shows every saved region. Each row:

- **Name** (bold)
- **Summary** — `minLat, minLon → maxLat, maxLon · z7–11`
- **Active-state stripe** on the left — solid green if active, faded if not.

Tap a row to toggle whether it's the active region (the green highlight on the map moves to it). Swipe a row left to reveal a single **Delete** button (no Edit for downloads — recreate if you want to change one).

---

## 10. Flight Plan side-drawer

**Menu → Flight Plan**

Saved named flight plans. Each row:

- **Name** (bold)
- **Point count** ("3 points")
- **Active-state stripe** on the left — solid magenta if active, faded if not.

Tap a row to activate that plan (line + Start / End markers appear on the map). Tap a row again to deselect (clear the active plan). Swipe a row left to reveal **Edit** and **Delete** buttons. Tap **`+ New flight plan`** to start a new one (opens the editor; see below).

### The Flight Plan editor

A full-screen overlay (not a side-drawer) with a dark backdrop that blocks taps to the map.

Form sections in order:

- **Name of Flight Plan** — required, 60-character max.
- **Start Point** — read-only lat/lon label + **`+ Add Start Point`** button.
- **Way Points** — vertical list of added points + **`+ Add Way Point`** button.
- **End Point** — read-only lat/lon label + **`+ Add End Point`** button.
- **Save** button at the bottom (primary).

To pick a point on the map:

1. Tap **`+ Add Start Point`** / **`+ Add Way Point`** / **`+ Add End Point`**. The editor hides, the map is left in view, and the map is now in "pick mode".
2. **Pan / zoom normally** to position the view.
3. **Long-press** the location you want — about ½ second hold. The lat/lon is captured, the editor re-shows with the new point inserted.

Long-press is the only way to drop a point. Single-tap is suppressed in pick mode so a missed tap doesn't drop a stray point.

Save requires a Name, a Start point, and an End point. Waypoints are optional. Saving writes to the Flight Plan store and sets the new plan as active; the editor closes and the list panel re-opens with the entry highlighted.

The **✕** at the top-right of the editor discards all changes.

---

## 11. Map Data side-drawer (attribution / About)

**Menu → Map Data**

Lists every data source the app uses, with the licence under which it is shared. Required reading for anyone redistributing the app.

Sections:

- **Basemap** — OpenStreetMap (ODbL / OSMF Tile Usage Policy).
- **Airspaces** — OpenFlightMaps OFMX, snapshot identifier and date.
- **Aerodromes & Helistops** — OpenFlightMaps OFMX (derived).
- **Navaids (VOR / DME / NDB)** — OpenFlightMaps OFMX (derived).
- **Obstacles** — South African Civil Aviation Authority (SACAA); the date the bundled CSV was packaged is shown; note that SACAA's published licence terms have not been confirmed and a redistributor should verify.
- **Ownship icon** — first-party (drawn by the project owner).
- **Project** — OpenFlightP; engine is first-party, vendored native libs (libpng, libjpeg-turbo, SQLite, miniz, earcut) are statically linked under their permissive licences.

---

## 12. The download-region overlay

While you're **dragging to define a new download region** (after tapping `+ New download`), a **dashed blue rectangle** appears on the map showing what you've selected so far. The rectangle updates in real time as you drag.

While there's an **active downloaded region**, a **solid green rectangle** is drawn on the map showing where it covers. The green rectangle is re-projected on every camera frame, so it tracks correctly as you pan / zoom or switch between NorthUp / HeadingUp.

---

## 13. The forward-proximity cone

When **Show cone** is on in the Alerts panel, a **green stroked triangle** is drawn on the map:

- Apex: the ownship position.
- Two corners: 5 nm ahead at heading ± 30°.

The triangle is **isotropic** — it stays isoceles even on non-square viewports (the projection rotates before applying per-axis aspect correction). The triangle re-anchors to the live ownship position on every frame in Follow mode; in Free mode it's anchored to the current camera view and updates as the ownship moves.

When you turn off Show cone, the cone hides and its cached ownship position is cleared, so re-enabling shows the cone at the *live* ownship position rather than the stale screen-locked position.

---

## 14. State that persists across launches

The following are saved to `SharedPreferences` every time you close the app (via the back button, the home button, or the recent-apps switcher):

| What | Restored as |
|------|-------------|
| Camera position (lat, lon, zoom) | The next launch reopens at this view |
| Ownship pose (lat, lon, heading, speed, altitude, valid) | The ownship icon restores to the same pose |
| Follow mode | `[FOLLOW]` / `[FREE]` |
| Orientation mode | `[NORTH↑]` / `[HDG↑]` |
| Filter layer + type masks | Filter side-drawer on next open |
| Alert thresholds and cone-visible | Alerts side-drawer on next open |
| Saved flight plans | Flight Plan side-drawer |
| Active flight plan | The active row in the Flight Plan list |
| Saved download regions + active region | Downloads side-drawer |

If the system kills the app under memory pressure (low-RAM kill), the persisted state is still there — when you reopen, you're back where you were.

---

## 15. Limitations and known issues

- **Phone form factor is supported but cramped.** A 7"+ tablet is the recommended device.
- **First-launch airspace fill** — on a fresh install the airspace overlay may render as "white outlines, no fill" once. The app rebuilds itself automatically on the first permission grant. From the second launch onwards it's correct. The underlying cause in the C++ init path is unresolved.
- **Not a certified navigation device.** Always cross-check against current official charts, NOTAMs, and ATC instructions. This app provides situational awareness; it does not replace certified avionics.
- **Tile server** — the basemap is fetched from OpenStreetMap's tile servers, which are intended for personal / hobby use. The OSMF Tile Usage Policy permits this for small audiences but explicitly forbids bulk / commercial use. If you need to redistribute the app at scale, swap the tile URL in the source code to a self-hosted tile server or a paid provider (Mapbox, Stadia, Thunderforest, MapTiler, etc.).
- **No compass calibration UI** — heading comes from the GPS track if no compass is available; if the device has a magnetometer, it uses that. Calibration depends on your device.
- **No background-location tracking.** The app only reads GPS while it's in the foreground.
- **No night-mode theme toggle.** The HUD chrome stays dark-on-light regardless of system theme.

---

## 16. Getting help and reporting bugs

The app installs a top-level uncaught-exception logger that writes a full stack trace under the `OpenFlightP` logcat tag. To capture a crash:

1. Connect the tablet to a computer with `adb`.
2. Run `adb logcat -s OpenFlightP libc DEBUG AndroidRuntime` from the terminal.
3. Reproduce the crash.
4. Send the logcat output to the project owner.

For non-crash issues, take a screenshot, note the camera position / zoom (the status overlay shows them), and send both.

---

*OpenFlightP is licensed under the MIT licence. See the `LICENSE` file in the repository for the full text and attribution requests.*