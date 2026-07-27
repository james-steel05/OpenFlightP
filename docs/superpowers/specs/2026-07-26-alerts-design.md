# Alerts Feature — Design

**Date**: 2026-07-26
**Status**: Draft (brainstorming complete; user approved all sections)

## 1. Goal

Add an "Obstacle Proximity Alerts" feature to OpenFlightP:

1. **Forward proximity cone** drawn on the map in front of the ownship, configured
   to a 30° half-angle and 5nm forward range. Outline-only, no fill. Honours
   heading-up rotation.
2. **Active alert stack** rendered at the bottom-right of the screen. Up to 5
   cards; each card shows an in-cone obstacle classified by clearance severity.
   Tap to dismiss.
3. **Alert side-drawer** (menu → Alerts) for customization: cone visibility
   toggle, yellow-alert clearance threshold (default 500 ft), red-alert
   clearance threshold (default 100 ft).
4. **Severity rules** (CAUT-style): clearance < 100 ft → red, < 500 ft → yellow.
5. **Persistence**: cone visibility + thresholds in SharedPreferences. No
   persistence for the alert list itself (it's recomputed every 100 ms).

## 2. Architecture (chosen: B — Java-side computation)

Engine exposes a thin **quadtree cone query** JNI:

```cpp
Java_..._nativeGetObstaclesInCone(minLat, minLon, maxLat, maxLon,
                                  idsOut[], latOut[], lonOut[],
                                  heightMSLOut[], heightAGLOut[],
                                  typeOut[])
    → returns int count (cap = 512)
```

Backed by `aviation::geo::ObstacleStore::visibleIds(...)` (already exists; the
cone AABB is the only input — out-of-cone candidates are filtered out in
Java). No engine tick cost, no new layer in the GL pipeline, no per-frame C++
allocations.

Java runs the eval every 100 ms on the UI thread (the existing
`overlayHandler` tick). Owns the alert list. Drives the stack view and the
cone overlay. The cone corners are re-projected every frame via the existing
`onRenderFrameCameraTick` hook (added for the green bbox in the download-UX
work), so the cone tracks the camera as the user pans / zooms.

## 3. Components

### 3.1 New Java classes

| File | Role |
|---|---|
| `app/src/main/java/com/openflightp/ui/AlertStore.java` | Owns the live `List<Alert>` (in-memory only) + dismissed-anti-flap set + threshold/visibility prefs. Hosts the inner `Alert` record (immutable: `int obstacleId; String type; double distanceM; double bearingDeg; double clearanceFt; Severity severity; long timestampMs;`) and `Severity` enum (`{ RED, YELLOW }`). Single source of truth for the Java side. |
| `app/src/main/java/com/openflightp/ui/AlertEvaluator.java` | Pure-static logic: ownship pose + thresholds + store → `List<Alert>`. Uses `MainActivity.nativeGetObstaclesInCone` for the quadtree query. Returns a new list; the store handles the anti-flap merge. |
| `app/src/main/java/com/openflightp/ui/AlertsSidePanel.java` | Right-anchored slide-in panel (mirror of KeySidePanel / FilterSidePanel). Hosts the cone toggle + 2 threshold stepper rows + hint. |
| `app/src/main/java/com/openflightp/ui/AlertStackView.java` | Bottom-right stack view (up to 5 cards). Tap to dismiss. |
| `app/src/main/java/com/openflightp/ui/ConeOverlayView.java` | Android View anchored over the GL surface. Draws the cone outline as a closed `Path` (4 corners), honouring heading-up via `nativeLatLonToScreen` × 4. |

### 3.2 New resources

| File | Role |
|---|---|
| `app/src/main/res/layout/view_alerts_panel.xml` | Alerts side-drawer layout. |
| `app/src/main/res/layout/item_alert_stepper_row.xml` | Reusable row with title + stepper (- / value / +). |
| `app/src/main/res/layout/view_alert_card.xml` | Single alert card (left colour stripe + title row + subtitle row). |

### 3.3 New JNI

```cpp
JNIEXPORT jint JNICALL
Java_com_openflightp_MainActivity_nativeGetObstaclesInCone(
    JNIEnv* env, jclass,
    jdouble minLat, jdouble minLon,
    jdouble maxLat, jdouble maxLon,
    jintArray idsOut,
    jdoubleArray latOut, jdoubleArray lonOut,
    jdoubleArray heightMSLOut, jdoubleArray heightAGLOut,
    jobjectArray typeOut);
```

Implemented in `native-lib.cpp`. Calls
`g_engine.obstaclesInBbox(minLat, maxLat, minLon, maxLon, &out)` which calls
`glState_->obstacleStore_.visibleIds(bbox, &out)` and fills the five parallel
arrays. Cap = 512 (matches `kMaxVisibleObstacles`). Returns the count actually
filled, or -1 if engine not ready.

`Engine::obstaclesInBbox` is the new façade method (mirrors
`Engine::screenToLatLon` / `Engine::latLonToScreen`). Lives in `Engine.hpp` /
`Engine.cpp`.

### 3.4 Files modified

| File | Change |
|---|---|
| `MainActivity.java` | `ensureAlertStore()`, `showAlertsPanel()`, `menu_alerts` branch in `showMainMenu`, `nativeGetObstaclesInCone` native declaration, alert eval tick in `overlayTick`. |
| `activity_main.xml` | Add `AlertStackView` (`layout_gravity="bottom|end"`, 12dp margin) and `ConeOverlayView` (`match_parent`, anchored above `boundingBoxOverlay` so the cone is on top of any active download bbox). Both `visibility="gone"` initially. |
| `main_menu.xml` | No change (`menu_alerts` already exists). |
| `Engine.hpp` / `Engine.cpp` | Add `obstaclesInBbox(...)` façade. |
| `native-lib.cpp` | Add `Java_..._nativeGetObstaclesInCone`. |
| `MapRenderer.java` | Call `MainActivity.onRenderFrameCameraTick()` already done (the download bbox uses it; cone reuses it). |

## 4. Data flow

```
every 100ms (overlayHandler tick in MainActivity):
    if (alertStore == null) return;       // user hasn't opened Alerts menu yet
    if (ownship == null || !ownship.valid) return;  // no GPS yet

    final List<Alert> candidates = AlertEvaluator.evaluate(
        ownship, alertStore.thresholds(), main);

    alertStore.replaceAll(candidates, ownship);  // merges w/ dismissed-anti-flap
    alertStackView.setAlerts(alertStore.alerts());
    if (alertStore.isConeVisible()) {
        coneOverlayView.setConeFromOwnship(ownship);
    }
every frame (MapRenderer.onDrawFrame → onRenderFrameCameraTick):
    if (coneOverlayView != null) coneOverlayView.recompute();
```

`alertStore.replaceAll(candidates, ownship)` does the anti-flap merge:
for each candidate, if its obstacle id is in `dismissedIds` and the
ownship has moved < 0.5nm AND < 5 minutes have passed since the
dismiss timestamp, the candidate is dropped. Otherwise it's included,
and any id no longer in `candidates` has its `dismissedIds` entry
cleared (so re-arming is automatic once the obstacle truly leaves the
alert state).

The cone overlay's `recompute()` projects its 4 stored lat/lon corners via
`nativeLatLonToScreen` (already added for the green download bbox) and rebuilds
the screen-space `Path`. When heading-up is toggled, the projection rotates
the corners and the cone stays locked to the world.

## 5. Alert evaluation algorithm

```
INPUT: ownship { lat, lon, altitudeMSL_ft, headingDeg, valid }
       thresholds { yellowFt, redFt }
       cone { halfAngleRad=30°, rangeM=5nm=9260m }

STEP 1: cone footprint AABB
    The cone is forward-only. Compute two endpoints via great-circle
    at range 5nm, bearing (heading + 30°) and (heading - 30°), from
    the ownship. Take minLat, maxLat, minLon, maxLon of the ownship
    plus the two endpoints → bbox AABB. (Backward directions
    heading+150° / -150° are NOT part of the cone — the cone
    extends only forward of the ownship.)

STEP 2: quadtree query
    candidates = nativeGetObstaclesInCone(bbox)   // ≤512 results

STEP 3: precise cone filter
    For each candidate:
        bearing = haversineBearing(ownship, cand)
        offset = wrap180(bearing - ownship.heading)
        if |offset| > 30° → skip
        distance = haversineDistance(ownship, cand)
        if distance > 9260m → skip

STEP 4: clearance classification
    clearanceFt = ownship.altitudeMSL - cand.heightMSL  // both ft
    if clearanceFt < redFt → severity = RED
    else if clearanceFt < yellowFt → severity = YELLOW
    else → skip

STEP 5: anti-flap
    If cand.id is in dismissedUntil set and within re-arm window
        (ownship moved < 0.5nm OR < 5min since dismiss) → skip
    Else if cand.id IS being newly added → include

OUTPUT: List<Alert>  (≤512 raw, typically 0-5 in flight)
```

Severity enum: `{ RED, YELLOW }` (no GREEN — clearance ≥ threshold = not an
alert at all). The classification is purely on `clearanceFt`:
`clearanceFt < redFt` → RED, `< yellowFt` → YELLOW, else drop. There is
**no `clearance > 0` gate** — ownship below obstacle top
(`clearanceFt < 0`) flows through the first branch and fires RED. So an
ownship passing vertically under an obstacle's top always raises a RED
alert (verified: ownship 4638 ft MSL under a 4662 ft MSL obstacle top
produced a "clearance −24 ft" RED card).

`heightOut[i]` must be the **obstacle top in feet MSL**, not the ground
elevation. The SACAA CSV splits these into two columns (`SiteELEVm`
ground + `HGTm` structure); the JNI converts to
`(elevM + heightM) * 3.28084` before handing to Java. Using ground
elevation alone would inflate every clearance by the site's ground
elevation in feet and silently demote in-cone RED/YELLOW alerts to
"none".

`AlertEvaluator` is a stateless utility class — all state lives in
`AlertStore`. The evaluator is pure Java (no Android imports), so it can be
unit-tested on the JVM with a mock `MainActivity` (a tiny interface).

## 6. UI

### 6.1 AlertsSidePanel (`view_alerts_panel.xml`)

```
┌────────────────────────────────────────────┐
│ Alerts                              ✕       │  ← 56dp header, #FF1B2128
├────────────────────────────────────────────┤
│  Show cone                       [ ◯  ● ]  │  ← master toggle row
├────────────────────────────────────────────┤
│  Yellow alert at                [- 500ft +] │  ← stepper (50..1000, step 50)
│  Red alert at                   [- 100ft +] │  ← stepper (50..500, step 50)
├────────────────────────────────────────────┤
│  Cone: 30° half-angle · 5nm forward         │  ← hint label
└────────────────────────────────────────────┘
```

The stepper row mirrors `item_filter_row.xml` visually but with three
children: title (TextView), `-` button (TextView), value (TextView), `+`
button (TextView). Buttons are 40dp × 40dp, value is centred between them.
Step-clamped; long-press not supported (YAGNI for first cut).

### 6.2 AlertStackView (bottom-right)

```
┌──────────────────┐
│ ⚠ Tower  230m →  │  ← type + distance + bearing arrow
│ 0507ft AGL       │  ← obstacle height
└──────────────────┘
```

Stacked vertically, anchored to bottom|end with margin `12dp`. Card width
`240dp`, height `wrap_content`. Background `#E61B2128`, left border 6dp
severity-coloured. Up to 5 visible; older ones fade out at 70% alpha.

Tap = dismiss (writes to `dismissedUntil` set with current ownship position
+ timestamp).

### 6.3 ConeOverlayView

A custom `View` overlaid on the GL surface. Same anchoring as
`BoundingBoxOverlayView` (`match_parent` width/height, `visibility="gone"`,
`clickable="false"`). Stores 4 lat/lon corners (computed from ownship pose +
cone params). On every frame, projects via `nativeLatLonToScreen` × 4. Draws
the closed `Path` with stroke-only paint. Stroke colour = `#FF00C853`
(translucent green). Stroke width = 4dp.

When the ownship is invalid (no GPS yet), the cone is hidden.

## 7. Persistence

Three keys in `SharedPreferences("alerts_prefs")`:

| Key | Type | Default |
|---|---|---|
| `cone_visible` | `boolean` | `true` |
| `yellow_threshold_ft` | `int` | `500` |
| `red_threshold_ft` | `int` | `100` |

Read on first access in `ensureAlertStore()`, written on every mutation
(toggle, stepper change). Restored in `onResume` via the same shared store.

No persistence for the alert list itself. The `dismissedUntil` set is also
transient — on process death the anti-flap timer resets (acceptable; the
anti-flap is for the flap-during-flight case, not for cross-session).

## 8. Testing

| Gate | Command |
|---|---|
| Host tests (must not regress) | `cmake --build app/src/test/cpp/build && ctest --test-dir app/src/test/cpp/build --output-on-failure` |
| NDK build | `./gradlew.bat :app:assembleDebug` |
| Java unit test | `./gradlew.bat :app:testDebugUnitTest` |

**New Java unit test**: `app/src/test/java/com/openflightp/ui/AlertEvaluatorTest.java`.
Plain JUnit 4 + a tiny `MainActivityProbe` interface (no Robolectric, no
test infra dependency). The probe returns the same shape as the real JNI:

```java
interface MainActivityProbe {
    int nativeGetObstaclesInCone(double minLat, double minLon,
                                 double maxLat, double maxLon,
                                 List<ObstacleSample> out);
}
```

Test cases:
- obstacle directly ahead, clearance 80 ft → RED
- obstacle ahead 200 ft, clearance 200 ft → YELLOW
- obstacle ahead 200 ft, clearance 600 ft → not in list
- obstacle behind → not in list
- obstacle at 45° off-axis → not in list
- obstacle 6nm ahead → not in list (out of cone range)
- dismissed obstacle re-arms after moving >0.5nm

The `AlertEvaluator` doesn't depend on Android, so the test runs on the
plain JVM under `:app:testDebugUnitTest` — no Robolectric, no Compose.

## 9. Out of scope (YAGNI for first cut)

- Per-obstacle-type threshold overrides (Filter panel pattern). User said
  "minimal".
- Voice / haptic / audio alert.
- Alert history / log on disk.
- C++ GL cone rendering (we're staying on Android Canvas per Section 3).
- Editing the cone half-angle / range from the panel.
- Per-obstacle-type enable / disable (Filter panel's per-type rows).