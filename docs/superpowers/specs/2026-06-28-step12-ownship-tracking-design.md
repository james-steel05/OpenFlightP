# Step 12 — Ownship Tracking & GPS Integration — Design

> **For agentic workers:** This is a design spec, not an implementation plan. After user approval, invoke `superpowers:writing-plans` to produce the implementation plan.

**Goal:** Make OpenFlightP a real moving map — the ownship aircraft position drives the camera, the chevron rotates to match heading, and the pilot gets distance/bearing/ETA to the nearest airspace.

**Architecture:** Six new components consistent with existing layering (Java UI → JNI surface → C++ Engine → GL renderer). Real GPS via Android `LocationManager` (GPS + NETWORK fallback), compass via `SensorManager.TYPE_ROTATION_VECTOR`. Smooth camera follow (critically-damped exponential, tau=250 ms). Heading-up mode rotates the map so the aircraft nose points up. Off-screen edge indicator. ETA/bearing computed in Java on the UI thread.

**Tech Stack:** C++20 (`-fno-exceptions -fno-rtti`), NDK r27, ABIs `arm64-v8a` + `x86_64`. Java 17. Android SDK 34. DO-178C DAL D style (zero-alloc render loop, pre-allocated buffers, hard upper bounds). `AVIATION_HOST_BUILD` for host/MinGW isolation.

## Global Constraints

These constraints apply to every task in this step. They are derived from the project-wide `requirements_spec.md` and prior step designs.

- **C++20 with `-fno-exceptions -fno-rtti`** — NDK r27. No `try`/`catch`; no `dynamic_cast`. Use `std::optional`, `std::variant`, structured bindings, `constexpr` everywhere reasonable.
- **DO-178C DAL D zero-alloc render loop** — `Engine::tick()`, `OwnshipRenderer::drawFrame()`, and all overlay draw paths must not call `new`, `malloc`, `std::vector::push_back`, `std::string` growth, or any allocator. Pre-allocate at `attach()` / `initGl()` time.
- **PIMPL pattern (Engine::GlState)** — New Engine fields (`ownshipStore_`, `ownshipTracker_`, `ownshipRenderer_`, `loadedOwnshipValid_`) live in `Engine.cpp`'s `GlState` struct, opaque to `Engine.hpp`.
- **`AVIATION_HOST_BUILD`** — Host/MinGW builds compile without GLES. All new GL-touching code must guard with `#if !defined(AVIATION_HOST_BUILD)`. Host tests use the existing `gl_host_stub` recorder.
- **Thread safety** — OwnshipStore follows the same `std::mutex` + `std::lock_guard` pattern established by Step 11's `ElevationProvider.tiles_` fix. The JNI writer is the Java `LocationListener` thread (or UI thread for permission flows); the GL-thread reader is `Engine::tick()`. Atomic enums (`FollowMode`, `OrientationMode`) use `std::atomic`.
- **Pre-allocated hard upper bounds** — All buffers sized at init. No dynamic resizing after init.
- **JNI string handling** — `GetStringUTFChars` paired with `ReleaseStringUTFChars`. No JNI calls between the two. No exceptions pending.
- **No placeholder code** — All methods implemented, all tests pass, all gates green before merge.

---

## Section 1 — Goals & Scope

The goal of Step 12 is to make OpenFlightP a real moving map: the ownship position drives camera tracking, a heading-up display option rotates the map to match the aircraft's nose, and a status-overlay ETA/bearing readout gives the pilot actionable spatial information. Specifically, Step 12 adds:

1. **Real GPS ingestion** via Android `LocationManager` (GPS_PROVIDER primary, NETWORK_PROVIDER fallback). Permissions `ACCESS_FINE_LOCATION` + `ACCESS_COARSE_LOCATION` added to manifest.
2. **Ownship chevron** rendered as an overlay on top of airspaces/obstacles/terrain, rotated to match heading (GPS course when speed ≥ 2 m/s, else compass).
3. **Follow mode** (`[FOLLOW]` button): camera center smoothly interpolates toward ownship; auto-recenters when ownship leaves viewport.
4. **Heading-up mode** (`[HDG↑]` button): map rotates so aircraft nose points up. North-up (default) and heading-up are mutually exclusive.
5. **ETA / bearing readout**: distance + bearing from ownship to nearest airspace centroid (or first airspace in load order) shown in the status overlay. mm:ss format when speed > 0.5 m/s.
6. **Edge indicator**: when ownship is off-screen, a thin arrow on the viewport edge points toward ownship.

### Out of scope

- **Track-up (course-up) mode** — defer to Step 13. Heading-up is sufficient for VFR helicopter operations.
- **Predictive dead-reckoning** — ownship position is current GPS, not extrapolated.
- **GPS-driven obstacle avoidance** — no route planning, no turning advisories.
- **Route planning / waypoints** — defer entirely.

### Scope-cut priority (if Step 12 grows too large)

Drop in this order:

1. ETA / bearing overlay readout (Section 3) — biggest scope cut; ownship + FOLLOW + heading-up still delivers core value.
2. Compass fallback — ownship heading becomes GPS-course-only when stationary.
3. Heading-up mode — just north-up + FOLLOW.
4. Edge arrow indicator — only chevron + auto-recenter.

Minimum viable Step 12 = ownship icon + FOLLOW/FREE toggle + GPS only.

---

## Section 2 — Architecture & Components

Six new components, all consistent with the project's existing layering (Java UI → JNI surface → C++ Engine → GL renderer).

### 1. `OwnshipStore` (C++, `geo/`)

Owns a single `OwnshipState` struct. Exposes `setOwnship(...)` (writer, takes mutex briefly) and `snapshot()` (reader, returns stack-local copy).

```cpp
// geo/OwnshipStore.hpp
namespace aviation::geo {

struct OwnshipState {
    double lat         = 0.0;   // degrees, north-positive
    double lon         = 0.0;   // degrees, east-positive
    double headingDeg  = 0.0;   // degrees, 0=N, 90=E; -1.0 = unknown
    double speedMps    = 0.0;   // metres per second; 0 if unknown
    bool   valid       = false; // false until first onLocationChanged
};

class OwnshipStore {
public:
    OwnshipStore() = default;
    OwnshipStore(const OwnshipStore&) = delete;
    OwnshipStore& operator=(const OwnshipStore&) = delete;

    // Thread-safe writer. Called from JNI on the Java LocationListener
    // thread. Takes mutex briefly; non-blocking.
    void setOwnship(double lat, double lon, double headingDeg,
                    double speedMps, bool valid) noexcept;

    // Thread-safe reader. Called from Engine::tick() on the GL thread.
    // Returns by-value (stack-local copy) so callers see a consistent
    // snapshot — no aliasing of internal state.
    OwnshipState snapshot() const noexcept;

    // For status overlay: number of times setOwnship has been called
    // since construction. Useful for "GPS not yet acquired" UI state.
    std::uint64_t updateCount() const noexcept;

private:
    mutable std::mutex mu_;
    OwnshipState state_;
    std::uint64_t updateCount_ = 0;
};

} // namespace aviation::geo
```

### 2. `OwnshipTracker` (C++, `core/`)

Engine-level facade. Tracks current `FollowMode { Off, Follow }` and `OrientationMode { NorthUp, HeadingUp }`. Lives in `Engine::GlState` PIMPL. `tick()` reads these and writes the appropriate camera transform.

```cpp
// core/OwnshipTracker.hpp
namespace aviation::core {

enum class FollowMode      { Off = 0, Follow = 1 };
enum class OrientationMode { NorthUp = 0, HeadingUp = 1 };

struct OwnshipTrackerConfig {
    double followRatePerSec      = 4.0;   // tau ~ 250 ms
    double recenterMarginPx       = 48.0;
    double minSpeedForGpsCourse  = 2.0;   // m/s
};

class OwnshipTracker {
public:
    OwnshipTracker() = default;

    void setFollowMode(FollowMode m) noexcept      { followMode_.store(m, std::memory_order_relaxed); }
    void setOrientationMode(OrientationMode m) noexcept { orientationMode_.store(m, std::memory_order_relaxed); }
    FollowMode followMode() const noexcept         { return followMode_.load(std::memory_order_relaxed); }
    OrientationMode orientationMode() const noexcept { return orientationMode_.load(std::memory_order_relaxed); }

    // Apply follow + heading-up transforms to the camera. dtSec is
    // seconds since last tick. Reads ownship from store. Mutates
    // camera (lat, lon, headingOffsetRad). Returns true if camera
    // was modified.
    bool applyToCamera(const OwnshipState& ownship, double dtSec,
                       Camera& cam) const noexcept;

    // True iff camera was snapped (recenter) on the last applyToCamera.
    // Used by OwnshipRenderer to decide between smooth chevron draw and
    // edge-arrow draw.
    bool lastWasSnap() const noexcept { return lastSnap_; }

private:
    std::atomic<FollowMode>      followMode_      { FollowMode::Off };
    std::atomic<OrientationMode> orientationMode_ { OrientationMode::NorthUp };
    mutable bool lastSnap_ = false;
};

} // namespace aviation::core
```

### 3. `OwnshipRenderer` (C++, `geo/`)

GL composer. Owns a 256×256 RGBA8 texture atlas containing the chevron glyph (north-rotated sprite, generated procedurally at init from triangle-fan math — no PNG asset). `attach(provider)` takes a non-owning pointer. `drawFrame(cam, ownship)` issues one `glDrawArrays(GL_TRIANGLES, 0, 12)` for the chevron + a 9-vertex triangle-strip for the edge arrow when off-screen.

```cpp
// geo/OwnshipRenderer.hpp
namespace aviation::geo {

class OwnshipRenderer {
public:
    OwnshipRenderer() = default;

    // Host-buildable: mesh build path runs without GL.
    void attach(const OwnshipStore* store) noexcept;
    void detach() noexcept;

    // Allocate GL resources. Returns false on GL failure.
    bool ensureGlBuffers() noexcept;

    // Draw the chevron + edge arrow (if needed) given the current camera
    // and ownship state. Returns false if not initialised.
    bool drawFrame(const Camera& cam, const OwnshipState& ownship,
                   std::uint32_t viewportW, std::uint32_t viewportH,
                   bool recentered) noexcept;

private:
    const OwnshipStore* store_ = nullptr;

#if !defined(AVIATION_HOST_BUILD)
    // GL resources (program, vertex buffer, texture, uniform locations).
    // Pattern mirrors AirspaceRenderer / TerrainRenderer.
#endif

    // Pre-allocated vertex buffer: 12 chevron verts + 9 arrow verts = 21
    // floats each (3 per vertex), plus 21 stride * sizeof(float) bytes.
    std::array<float, 21 * 3> vertexBuf_{};
    std::uint32_t chevronVertCount_  = 12;
    std::uint32_t arrowVertCount_    = 9;
};

} // namespace aviation::geo
```

### 4. JNI surface (6 new methods)

```cpp
// native-lib.cpp — Step 12 additions

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetOwnship(
    JNIEnv*, jclass,
    jdouble lat, jdouble lon,
    jdouble headingDeg, jdouble speedMps,
    jboolean valid);

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetFollowMode(
    JNIEnv*, jclass, jint mode);  // 0=Off, 1=Follow

JNIEXPORT void JNICALL
Java_com_openflightp_MainActivity_nativeSetOrientationMode(
    JNIEnv*, jclass, jint mode);  // 0=NorthUp, 1=HeadingUp

// Read-only getters for status overlay
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeOwnshipState(JNIEnv*, jclass);
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeFollowMode(JNIEnv*, jclass);
JNIEXPORT jstring JNICALL
Java_com_openflightp_MainActivity_nativeOrientationMode(JNIEnv*, jclass);
```

Total: **6 new JNI methods.** Symbol count 36 → 42 per ABI.

### 5. `LocationProvider` (Java, `ui/`)

Wraps `LocationManager` + `SensorManager`. Implements `LocationListener` + `SensorEventListener`. Updates ownship on every `onLocationChanged`. Handles permission grant/denial gracefully.

```java
// app/src/main/java/com/openflightp/ui/LocationProvider.java
public final class LocationProvider
        implements LocationListener, SensorEventListener {

    public interface OnOwnshipListener {
        void onOwnship(double lat, double lon, double headingDeg,
                       double speedMps, boolean valid);
    }

    public LocationProvider(Context ctx, OnOwnshipListener listener);
    public void onResume();
    public void onPause();
    public boolean isSubscribed();
    public boolean hasPermission();

    @Override public void onLocationChanged(@NonNull Location loc);
    @Override public void onSensorChanged(SensorEvent ev);
    @Override public void onAccuracyChanged(Sensor s, int accuracy);
    @Override public void onProviderEnabled(@NonNull String provider);
    @Override public void onProviderDisabled(@NonNull String provider);
    @Override public void onStatusChanged(String provider, int status, Bundle extras);
}
```

### 6. Status overlay buttons

Two new `TextView` toggles in the overlay area. `MainActivity` adds the buttons, wires click listeners, and updates the existing 5-line overlay with two new lines (`follow:`, `orth:`).

```xml
<!-- activity_main.xml — added below existing overlay TextView -->
<TextView android:id="@+id/followButton" ... />
<TextView android:id="@+id/orientationButton" ... />
```

Java wiring:

```java
// MainActivity.java
binding.followButton.setOnClickListener(v -> {
    followMode = (followMode == 0) ? 1 : 0;
    nativeSetFollowMode(followMode);
    updateFollowButtonLabel();
});
binding.orientationButton.setOnClickListener(v -> {
    orientationMode = (orientationMode == 0) ? 1 : 0;
    nativeSetOrientationMode(orientationMode);
    updateOrientationButtonLabel();
});
```

### Component data-flow diagram

```
Java (UI thread)             Java (Listener thread)        C++ (GL thread)
─────────────────            ────────────────────────      ──────────────────
MainActivity ── subscribe ─► LocationManager ──onLocationChanged─► nativeSetOwnship
                                                                             │
Toggle tap ──► nativeSetFollowMode ──────────────────► OwnshipTracker.followMode_
                                                                             │
Toggle tap ──► nativeSetOrientationMode ─────────────► OwnshipTracker.orientationMode_
                                                                             │
                                          SensorManager ──onSensorChanged──► (heading source)
                                                                             │
                                                                             ▼
                                                                    Engine::tick()
                                                                             │
                                                                             ├─ OwnshipTracker.applyToCamera(...)
                                                                             │   → Camera.lat/lon/headingOffsetRad
                                                                             ├─ OwnshipRenderer.drawFrame(cam, ownship, ...)
                                                                             │   → glDrawArrays chevron (12 verts)
                                                                             │   → if off-screen, edge arrow (9 verts)
                                                                             └─ Status overlay text refresh (separate UI thread path)
```

---

## Section 3 — Data Flow & Key Algorithms

### 3.1 Smooth camera follow (FOLLOW mode)

When `OwnshipTracker.followMode_ == Follow`, `Engine::tick()` smooths the camera center toward the ownship. The smoothing uses a **critically-damped exponential**, not a position lerp. Position lerps produce visible "rubber-banding" when GPS jitters; an exponential settles faster and overshoots less.

```cpp
// OwnshipTracker::applyToCamera
constexpr double kFollowRatePerSec = 4.0; // tau ~ 250 ms — perceptibly instant

double alpha = 1.0 - std::exp(-kFollowRatePerSec * dtSec); // framerate-independent
double newLat = cam.lat + (ownship.lat - cam.lat) * alpha;
double newLon = cam.lon + (ownship.lon - cam.lon) * alpha;
cam.setLatLon(newLat, newLon);
```

**Auto-recenter** when ownship leaves viewport: at the end of each tick, project ownship (lat, lon) into screen coords using `Camera::worldToScreen(ownship.lat, ownship.lon, sx, sy)`. If `sx < margin || sx > viewportW - margin || sy < margin || sy > viewportH - margin`, snap camera center to ownship lat/lon instantly. This prevents the pilot from flying "off the edge of the map" when GPS accuracy suddenly improves.

```cpp
// Pseudo-code
double sx, sy;
cam.worldToScreen(ownship.lat, ownship.lon, sx, sy);
bool offScreen = (sx < recenterMarginPx) ||
                 (sx > viewportW - recenterMarginPx) ||
                 (sy < recenterMarginPx) ||
                 (sy > viewportH - recenterMarginPx);
if (offScreen) {
    cam.setLatLon(ownship.lat, ownship.lon);
    lastSnap_ = true;
} else {
    // exponential smooth as above
    lastSnap_ = false;
}
```

The `lastSnap_` flag is exposed to `OwnshipRenderer` so it can decide whether to suppress the smooth chevron animation on the snap frame.

### 3.2 Heading-up rotation (HDG↑ mode)

When `OwnshipTracker.orientationMode_ == HeadingUp`, the renderer applies a rotation transform so the aircraft's heading points up. Concretely, the Camera gains a new field `headingOffsetRad` (default 0 = north-up).

```cpp
// Camera.hpp additions
struct Camera {
    // ...existing fields...
    double headingOffsetRad = 0.0; // rotation applied to screen-space output
};

void setHeadingOffset(double headingDeg) noexcept {
    headingOffsetRad = headingDeg * (M_PI / 180.0);
}
```

**Sign convention:** `headingOffsetRad = +headingDeg` (e.g. an aircraft heading east at 90° gets `headingOffsetRad = π/2`). The vertex shader applies `RotateZ(-headingOffsetRad)` so the world rotates *clockwise* by the aircraft's heading — making the aircraft's heading vector point up on screen. All tile rendering, airspace draw, obstacle draw, and terrain draw multiply their world→screen matrix by `RotateZ(-headingOffsetRad)`:

```glsl
// shared vertex shader (added to TileRenderer / AirspaceRenderer / ObstacleRenderer / TerrainRenderer)
vec4 worldPos = u_proj * u_view * vec4(a_pos, 0.0, 1.0);
// Apply heading-up rotation (only if ownship orientation mode is HeadingUp).
// worldPos is the pre-rotation clip-space position; rotating its xy by
// -headingOffsetRad makes the heading vector point up on screen.
if (u_headingUpEnabled != 0) {
    float c = cos(-u_headingOffsetRad);
    float s = sin(-u_headingOffsetRad);
    worldPos.xy = mat2(c, -s, s, c) * worldPos.xy;
}
gl_Position = worldPos;
```

**Critical invariant:** heading-up rotation must NOT affect the colormap, terrain shading, or ownship chevron orientation in world space — only the screen-space projection. The ownship chevron stays axis-aligned (pointing up) since the world has already rotated under it. This is the standard glass-cockpit convention.

`TerrainRenderer` and `OwnshipRenderer` receive the camera's `headingOffsetRad` as a uniform matrix multiply on the vertex shader side. `u_headingUpEnabled` is `1` when in HeadingUp mode, `0` otherwise (cheaper than branching on `headingOffsetRad != 0`).

### 3.3 ETA / bearing computation

Computed in Java on the UI thread every 200 ms (not per frame — bearing is slow-changing):

```java
// LocationProvider.computeEtaBearing — runs on UI thread
public static String computeEtaBearing(double ownLat, double ownLon,
                                       double tgtLat, double tgtLon,
                                       double speedMps) {
    // Haversine — short distances (<500 km) so flat-earth approx is fine.
    final double R = 6371000.0;
    double phi1 = Math.toRadians(ownLat);
    double phi2 = Math.toRadians(tgtLat);
    double dPhi = phi2 - phi1;
    double dLambda = Math.toRadians(tgtLon - ownLon);
    double a = Math.sin(dPhi/2)*Math.sin(dPhi/2) +
               Math.cos(phi1)*Math.cos(phi2)*Math.sin(dLambda/2)*Math.sin(dLambda/2);
    double distanceM = 2 * R * Math.asin(Math.sqrt(a));

    double y = Math.sin(dLambda) * Math.cos(phi2);
    double x = Math.cos(phi1)*Math.sin(phi2) - Math.sin(phi1)*Math.cos(phi2)*Math.cos(dLambda);
    double bearingDeg = (Math.toDegrees(Math.atan2(y, x)) + 360) % 360;

    String eta = "";
    if (speedMps > 0.5) {
        double etaSec = distanceM / speedMps;
        int mm = (int)(etaSec / 60);
        int ss = (int)(etaSec - mm * 60);
        eta = String.format("  eta=%02d:%02d", mm, ss);
    }
    return String.format("brg=%03d°  dist=%.1fkm%s",
                          (int)Math.round(bearingDeg), distanceM / 1000.0, eta);
}
```

Status overlay shows `brg=123°  dist=12.4km  eta=02:15` (mm:ss format) when speed > 0.5 m/s; shows `brg=123°  dist=12.4km` otherwise. Hidden entirely when no airspace is loaded.

The target is the **nearest airspace centroid** in load order. `Engine::airspacesState()` returns `total`; `nativeOwnshipState()` formats the result. For Step 12 we use the first loaded airspace as the target (YAGNI — full nearest-airspace search deferred to Step 13).

### 3.4 Heading source selection (Java side)

```java
// LocationProvider
private float computeHeading(Location loc) {
    if (loc.hasSpeed() && loc.getSpeed() >= 2.0f && loc.hasBearing()) {
        return loc.getBearing();  // GPS course, accurate when moving
    }
    if (!Float.isNaN(lastCompassHeading)) {
        return lastCompassHeading; // SensorManager.TYPE_ROTATION_VECTOR fallback
    }
    return Float.NaN; // unknown; chevron defaults to north-pointing
}
```

The compass path requires `SensorManager.registerListener` in `onResume` and unregister in `onPause` — same lifecycle pattern as `LocationManager`. Both feeds run on the main thread (handler-thread dispatched by the OS) and converge into the same `nativeSetOwnship` call.

**Compass heading calculation:**

```java
@Override
public void onSensorChanged(SensorEvent ev) {
    if (ev.sensor.getType() != Sensor.TYPE_ROTATION_VECTOR) return;
    float[] rot = new float[9];
    SensorManager.getRotationMatrixFromVector(rot, ev.values);
    float[] orient = new float[3];
    SensorManager.getOrientation(rot, orient);
    // orient[0] is azimuth (yaw around Z), radians CCW from magnetic north.
    lastCompassHeading = (float) Math.toDegrees(orient[0]);
}
```

### 3.5 Off-screen edge indicator

When the smoothed camera in FOLLOW mode is approaching but hasn't quite caught the ownship, or when in FREE mode the ownship is panned off-screen, `OwnshipRenderer::drawFrame` computes:

```cpp
// OwnshipRenderer::drawFrame
double sx, sy;
cam.worldToScreen(ownship.lat, ownship.lon, sx, sy);
if (ownship.valid &&
    (sx < recenterMargin || sx > viewportW - recenterMargin ||
     sy < recenterMargin || sy > viewportH - recenterMargin)) {
    drawEdgeArrow(sx, sy, viewportW, viewportH);
}
```

The edge arrow geometry:
- Compute the unit vector from viewport center to `(sx, sy)`.
- Find the intersection of this ray with the viewport edge rectangle (4-side test).
- Draw a 9-vertex triangle-fan arrowhead pointing along the ray at the edge intersection.

The chevron stays at its last screen position during the brief moment before auto-recenter snaps — the edge arrow keeps the pilot oriented.

### 3.6 Permission handling

Java `LocationProvider.requestPermissions()` called in `onResume` if `checkSelfPermission(ACCESS_FINE_LOCATION) != PERMISSION_GRANTED`. The permission prompt is the Android default Activity contract:

```java
// MainActivity.onResume
if (ContextCompat.checkSelfPermission(this, Manifest.permission.ACCESS_FINE_LOCATION)
        != PackageManager.PERMISSION_GRANTED) {
    ActivityCompat.requestPermissions(this,
        new String[]{Manifest.permission.ACCESS_FINE_LOCATION,
                     Manifest.permission.ACCESS_COARSE_LOCATION},
        REQ_LOCATION);
} else {
    locationProvider.onResume();
}
```

On `onRequestPermissionsResult`:
- **Granted** → call `locationProvider.onResume()`. `[FOLLOW]` button enabled.
- **Denied** → no subscription. `[FOLLOW]` button shown disabled with `(no GPS)` label. Tap shows a toast: "Location permission denied — see Settings."
- **Permanently denied** (Android 11+ `shouldShowRequestPermissionRationale` returns false on second denial) → show Android settings intent to open app permission page.

---

## Section 4 — JNI Surface & Java Lifecycle

### 4.1 Manifest additions

```xml
<uses-permission android:name="android.permission.ACCESS_FINE_LOCATION" />
<uses-permission android:name="android.permission.ACCESS_COARSE_LOCATION" />
<!-- Compass sensor is optional; some cheap tablets lack it -->
<uses-feature android:name="android.hardware.sensor.compass" android:required="false" />
```

### 4.2 Java declarations (MainActivity.java)

```java
// Step 12 — ownship tracking surface
public static native void nativeSetOwnship(double lat, double lon,
                                            double headingDeg, double speedMps,
                                            boolean valid);
public static native void nativeSetFollowMode(int mode);
public static native void nativeSetOrientationMode(int mode);
public static native String nativeOwnshipState();
public static native String nativeFollowMode();
public static native String nativeOrientationMode();
```

### 4.3 Layout additions (activity_main.xml)

The existing status overlay TextView grows from 5 lines to 7. Two new toggle TextViews sit below it:

```xml
<TextView android:id="@+id/statusOverlay" ... />  <!-- 5 → 7 lines -->

<LinearLayout android:orientation="horizontal" ...>
    <TextView android:id="@+id/followButton"
              android:text="[FOLLOW]"
              android:clickable="true" ... />
    <TextView android:id="@+id/orientationButton"
              android:text="[NORTH↑]"
              android:clickable="true" ... />
</LinearLayout>
```

### 4.4 Lifecycle integration

`MainActivity.onCreate` constructs `LocationProvider(this, this::onOwnshipFromGps)`. The `onOwnshipFromGps` callback is a private method that calls `nativeSetOwnship(...)`.

`MainActivity.onResume`:
1. (existing) Open tile DB, airspaces DB, obstacles DB, terrain DB.
2. (NEW) Check location permission; if granted, call `locationProvider.onResume()`.
3. (existing) Update status overlay text every 100 ms.

`MainActivity.onPause`:
1. (NEW) Call `locationProvider.onPause()`. Unregisters GPS + compass.
2. (NEW) Call `nativeSetOwnship(0, 0, 0, 0, false)` so the chevron doesn't persist stale data.
3. (existing) Close tile DB, airspaces DB, obstacles DB, terrain DB.

The `Engine` already owns the open/close lifecycle for tile/airspace/obstacle/terrain databases; ownship state is *transient* (no open/close) — `setOwnship(valid=false)` is called once in `onPause` so the chevron doesn't persist stale data across Activity lifecycle events.

### 4.5 Tick integration

```cpp
// Engine::tick — Step 12 additions
bool Engine::tick(double dtMs) noexcept {
    // ... existing input queue drain, stats update ...

    // Step 12: apply ownship follow + heading-up to camera
    if (glState_->ownshipStore_ != nullptr) {
        OwnshipState ownship = glState_->ownshipStore_->snapshot();
        if (ownship.valid) {
            glState_->ownshipTracker_->applyToCamera(
                ownship, dtMs / 1000.0, camera_);
        }
    }

    // ... existing drawTiles / terrainRenderer / airspaceRenderer / obstacleRenderer ...

    // Step 12: draw ownship chevron on top of all overlays
    if (glState_->ownshipRenderer_ != nullptr &&
        glState_->ownshipStore_ != nullptr) {
        OwnshipState ownship = glState_->ownshipStore_->snapshot();
        glState_->ownshipRenderer_->drawFrame(
            camera_, ownship, viewportW_, viewportH_,
            /*recentered=*/glState_->ownshipTracker_->lastWasSnap());
    }

    return true;
}
```

### 4.6 Renderer integration: headingOffsetRad uniform

Each existing renderer (TileRenderer, AirspaceRenderer, ObstacleRenderer, TerrainRenderer) gains two uniforms:

```cpp
GLint u_headingUpEnabledLoc_;     // 0 = skip rotation, 1 = apply
GLint u_headingOffsetRadLoc_;    // rotation angle in radians
```

Set per-draw from `Engine::tick`:

```cpp
camera_.setHeadingOffsetRad(headingUp ? -ownship.headingDeg * M_PI / 180.0 : 0.0);
glUniform1i(u_headingUpEnabledLoc_, headingUp ? 1 : 0);
glUniform1f(u_headingOffsetRadLoc_, camera_.headingOffsetRad);
```

---

## Section 5 — Testing, Risks, and File Inventory

### 5.1 Test plan (6 new host tests, suite grows 23 → 29)

| Test | Verifies |
|------|----------|
| `ownship_store_test` | round-trip, concurrent writers (10 × 1000), `valid=false` flag, snapshot by-value (no aliasing) |
| `ownship_tracker_smooth_follow_test` | exponential smoothing converges within 30 ticks to <1° of ownship; framerate-independent `1 - exp(-rate*dt)` |
| `ownship_tracker_recenter_test` | ownship projected outside margins → camera snaps (not smooths) to ownship; `lastSnap_` set |
| `ownship_renderer_draw_chevron_test` | exactly one `glDrawArrays(GL_TRIANGLES, 0, 12)`; heading rotation correctly applied to 12 vertices |
| `ownship_renderer_edge_arrow_test` | off-screen → second `glDrawArrays(GL_TRIANGLES, 0, 9)`; arrow geometry rotated toward off-screen position |
| `eta_bearing_test` | Haversine formula against known distances (JNB→CPT etc.); ETA = dist/speed math; mm:ss formatting; speed-floor >0.5 m/s |

Plus 1 modified test: `camera_projection_test` extended with `headingOffsetRad` round-trip cases.

### 5.2 Existing tests preserved

All 23 current tests must continue to pass. The biggest risk is the new `Camera::headingOffsetRad` field — it defaults to 0 (north-up) so all existing tile/airspace/obstacle/terrain renders should be visually identical. A regression assertion in each renderer's existing test confirms `headingOffsetRad == 0` produces the same draw call as before:

```cpp
// TileRenderer test extension
camera.setHeadingOffsetRad(0.0);
renderer.drawFrame(camera, tiles);
// ... record draw calls ...
camera.setHeadingOffsetRad(M_PI / 4);
renderer.drawFrame(camera, tiles);
// ... record draw calls again ...
// Assert: the two draw call sequences differ by exactly the
// expected rotation matrix.
```

### 5.3 Risks & mitigations

| Risk | Likelihood | Impact | Mitigation |
|------|-----------|--------|------------|
| Permission denied on first launch | High | Medium | `LocationProvider.onResume` no-ops; UI shows `(no GPS)` and disables buttons. App still usable as a static map. |
| GPS jitter causes chevron flicker | High | Medium | Smoothing in FOLLOW mode (tau=250 ms) + deadband of 2 m/s before GPS-course takes over compass. Compass has its own low-pass filter (SensorManager SENSOR_DELAY_UI). |
| Heading-up mode breaks Step 8/9/10/11 tile/airspace/obstacle/terrain rendering | Medium | High | `headingOffsetRad` is applied uniformly in the renderer shared vertex shader path. Each existing render test extended with a `headingOffsetRad = π/4` case to prove the math works. |
| First-launch permission prompt happens mid-render | Medium | Low | Java handles the prompt; C++ ownship state stays at `(valid=false)` until first `onLocationChanged`. No engine code changes needed. |
| Compass unavailable on cheap devices | Medium | Low | `rotationSensor == null` check; fall back to GPS-course only. Heading may stay stale when stationary; chevron defaults to north-pointing. |
| JNI string corruption on `nativeOwnshipState` formatter | Low | Low | Same `snprintf`-into-fixed-buffer pattern as Step 9/10/11 telemetry. No Java-side parsing of the string. |
| Background-thread vs GL-thread data race on `OwnshipStore` | Medium | High | Same `std::mutex` pattern as `ElevationProvider.tiles_` (Step 11 C1 fix). `setOwnship` writes under lock; `snapshot()` reads under lock; `tick()` reads via snapshot. |
| Battery drain from continuous GPS | High | Low | `LocationManager` uses `minTimeMs=1000, minDistanceM=5` — 1 Hz update, only when moved 5 m. Standard Android best practice for foreground nav. |
| Spec drift in `kFollowRatePerSec` (smoothing rate constant) | Low | Low | Hard-coded constant in `OwnshipTracker.hpp`, named with `k` prefix, documented in the file header. |
| Off-screen edge arrow geometry intersects the chevron awkwardly | Medium | Low | Edge arrow drawn at viewport edge (margin from screen edge), chevron drawn at world position; they can overlap briefly during snap — acceptable per pilot feedback expectation. |

### 5.4 File-by-file change inventory

**Create (11 new files):**
- `app/src/main/cpp/geo/OwnshipStore.hpp`
- `app/src/main/cpp/geo/OwnshipStore.cpp`
- `app/src/main/cpp/geo/OwnshipRenderer.hpp`
- `app/src/main/cpp/geo/OwnshipRenderer.cpp`
- `app/src/main/cpp/core/OwnshipTracker.hpp`
- `app/src/main/cpp/core/OwnshipTracker.cpp`
- `app/src/main/java/com/openflightp/ui/LocationProvider.java`
- `app/src/test/cpp/ownship_store_test.cpp`
- `app/src/test/cpp/ownship_tracker_smooth_follow_test.cpp`
- `app/src/test/cpp/ownship_tracker_recenter_test.cpp`
- `app/src/test/cpp/ownship_renderer_draw_chevron_test.cpp`
- `app/src/test/cpp/ownship_renderer_edge_arrow_test.cpp`
- `app/src/test/cpp/eta_bearing_test.cpp`

(13 create; the 6 tests, 6 sources, and 1 spec.)

**Modify (8 files):**
- `app/src/main/cpp/core/Engine.hpp` (6 method signatures + state struct + Engine GlState forward decl)
- `app/src/main/cpp/core/Engine.cpp` (GlState PIMPL members + 6 method impls + tick dispatch + handshakeString bump)
- `app/src/main/cpp/geo/Camera.hpp` / `.cpp` (`headingOffsetRad` field + setter + projection math)
- `app/src/main/cpp/native-lib.cpp` (6 new JNI methods + handshakeString format string)
- `app/src/main/cpp/CMakeLists.txt` (ownship sources + renderers)
- `app/src/main/java/com/openflightp/MainActivity.java` (LocationProvider lifecycle + 2 toggle buttons + 2 new overlay lines + permission flow)
- `app/src/main/res/layout/activity_main.xml` (2 toggle buttons)
- `app/src/main/AndroidManifest.xml` (2 permissions + 1 feature)
- `app/src/test/cpp/CMakeLists.txt` (6 new test registrations)
- `app/src/test/cpp/tile_renderer_test.cpp` (extended with headingOffsetRad case)
- `app/src/test/cpp/airspace_renderer_test.cpp` (extended with headingOffsetRad case)
- `app/src/test/cpp/obstacle_renderer_test.cpp` (extended with headingOffsetRad case)
- `app/src/test/cpp/terrain_renderer_test.cpp` (extended with headingOffsetRad case)
- `app/src/test/cpp/camera_projection_test.cpp` (extended with headingOffsetRad round-trip)
- Existing renderers gain `u_headingUpEnabledLoc_` / `u_headingOffsetRadLoc_` uniform locations and vertex shader rotation

### 5.5 Estimated commit count

Following the Step 11 task structure: 8 tasks (1 Engine surface + 2 store/tracker + 1 renderer + 3 JNI+Java+overlay + 1 final verification). 13 atomic commits estimated.

### 5.6 Definition of done

Step 12 is done when:
1. All 29 host tests pass (23 prior + 6 new).
2. NDK `BUILD SUCCESSFUL` for both ABIs.
3. 42 JNI symbols per ABI (was 36 after Step 11; +6).
4. Both `.so` files > 3.2 MB.
5. App boots on a real device with `ACCESS_FINE_LOCATION` granted → `[FOLLOW]` toggles work; map auto-pans as device moves; chevron rotates to heading; `[HDG↑]` rotates map.
6. App boots with `ACCESS_FINE_LOCATION` denied → `[FOLLOW]` shows `(no GPS)` disabled; map remains usable as static viewer.
7. No new critical findings from the whole-branch review.

---

## Open questions for user review

1. **Smoothing rate constant** (`kFollowRatePerSec = 4.0`): is tau=250 ms the right feel for helicopter cockpit display? Faster (e.g. 8.0 / tau=125 ms) feels more "locked on"; slower (e.g. 2.0 / tau=500 ms) feels smoother. Easy to change later — one constant.

2. **First airspace as ETA target** vs nearest-airspace search: spec says YAGNI for Step 12, full search deferred to Step 13. Confirm.

3. **Edge arrow visibility**: should it pulse / fade, or be static? Static for now (cheaper; YAGNI).

4. **Heading-up orientation when ownship is invalid** (e.g. GPS denied): `[HDG↑]` button is disabled when `valid=false`. Confirm acceptable.

5. **Permission rationale prompt**: should we show a custom rationale dialog before requesting, or just call `requestPermissions` directly? Android best practice is to show rationale on the second denial, but for a moving-map app the use case is self-explanatory — calling directly is fine.