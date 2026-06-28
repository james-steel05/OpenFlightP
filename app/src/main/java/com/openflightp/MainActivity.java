package com.openflightp;

import androidx.annotation.NonNull;
import androidx.appcompat.app.AppCompatActivity;

import android.Manifest;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.content.res.AssetManager;
import android.view.Surface;
import android.widget.TextView;

import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;
import com.openflightp.databinding.ActivityMainBinding;
import com.openflightp.ui.LocationProvider;

import java.io.File;

public class MainActivity extends AppCompatActivity {

    // Step 1 (M1) of build_plan.md: load the C++20 native engine. The
    // library name is defined in app/src/main/cpp/CMakeLists.txt as
    // `aviation_engine`.
    static {
        System.loadLibrary("aviation_engine");
    }

    private ActivityMainBinding binding;

    /** File backing the bundled MBTiles database opened in onResume. */
    private File regional;

    /**
     * 100 ms overlay refresh loop. {@link #refreshStatusOverlay()} is
     * re-posted on the main-thread Handler so the status TextView shows
     * the live camera + frame-stats string without a per-frame UI cost.
     */
    private final Handler overlayHandler = new Handler(Looper.getMainLooper());

    private static final long OVERLAY_REFRESH_MS = 100L;

    // Step 12 — ownship tracking lifecycle.
    private static final int REQ_LOCATION = 1001;
    private LocationProvider locationProvider;
    private int followMode = 0;       // 0 = Off (FREE), 1 = Follow
    private int orientationMode = 0;  // 0 = NorthUp, 1 = HeadingUp

    private final Runnable overlayTick = new Runnable() {
        @Override
        public void run() {
            refreshStatusOverlay();
            overlayHandler.postDelayed(this, OVERLAY_REFRESH_MS);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        binding = ActivityMainBinding.inflate(getLayoutInflater());
        setContentView(binding.getRoot());

        // Step 12 — wire the ownship toggle buttons. followButton and
        // orientationButton come from the layout (activity_main.xml).
        // Follow toggles smooth camera tracking; Orientation toggles
        // north-up vs heading-up. Label updates run after the listener
        // fires so the overlay reflects the new state immediately.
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
        updateFollowButtonLabel();
        updateOrientationButtonLabel();

        // Step 5 mbtiles file — reused by onResume to open the bundled
        // tile database against the native engine.
        regional = new File(getFilesDir(), "regional_smoke.mbtiles");

        // Display the C++ handshake string in the status overlay. This
        // is the M1 verification path: if the TextView populates, the
        // CMake/NDK build, JNI linkage, and System.loadLibrary call
        // are all proven working.
        TextView tv = binding.statusOverlay;
        tv.setText(nativeHandshake());

        // M2 storage wiring. Failure of any individual call is logged
        // to logcat and the corresponding feature is silently disabled;
        // the TextView is appended with the cache size once storage is
        // up so the user can see it without needing logcat.
        HttpClient http = new HttpClient();
        nativeSetHttpClient(http);

        File offline = new File(getFilesDir(), "offline.mbtiles");
        File cache   = new File(getCacheDir(), "session_cache.db");
        nativeOpenOfflineStore(offline.getAbsolutePath());
        nativeOpenSessionCache(cache.getAbsolutePath());

        tv.append("  cache=" + nativeGetCacheSize() + "B");

        // M3 wiring — optional data files. The OpenAir + obstacle files
        // are not bundled in the APK so these calls will return 0 in a
        // stock install; the methods exist so a future file-import flow
        // can populate the engine without a rebuild.
        File openAir  = new File(getFilesDir(), "openair.txt");
        File obstacles = new File(getFilesDir(), "obstacles.csv");
        int airspaceCount = nativeLoadOpenAir(openAir.getAbsolutePath());
        int obstacleCount = nativeLoadObstacles(obstacles.getAbsolutePath());
        tv.append("  air=" + airspaceCount + " obs=" + obstacleCount);

        // M3 / Step 4 smoke probe — triangulates the first airspace if any
        // were loaded. Triangulation is one-shot at engine startup, not
        // per-vertex, so calling it from onCreate is acceptable.
        float[] tris = nativeTriangulateAirspace(0);
        tv.append("  t0=" + (tris == null ? -1 : tris.length));

        // M2 / Step 5 smoke probe — request a tiny z=5..5 download around
        // Johannesburg. With no internet the count will be 0; the call exercises
        // the bounding-box math + schema setup end-to-end.
        int dl = nativeDownloadRegion(-26.5, 27.5, -26.0, 28.5, 5, 5,
                                      regional.getAbsolutePath());
        tv.append("  dl=" + dl);

        // M4 / Step 6 smoke probe — query an unloaded cache. Expected value
        // is NaN; the call exercises the JNI path end-to-end.
        double e = nativeQueryElevation(-26.1392, 28.2460);
        tv.append("  e=" + (Double.isNaN(e) ? "NaN" : String.valueOf(e)));

        // The MapGLSurfaceView / MapRenderer now own the GL init/draw
        // lifecycle. The M5 smoke probe (nativeInitGl(640, 480, 0L),
        // nativeDrawTestTriangle, nativeFrameStats) has been removed —
        // Step 8 replaces it with the live render path.
    }

    @Override
    protected void onResume() {
        super.onResume();

        // Open the bundled MBTiles file and seed the camera at
        // Johannesburg (FAOR-ish), zoom 11. The native side returns
        // false if the file is missing or empty; the engine stays
        // quiescent and the overlay reports the lack of tiles.
        if (regional != null) {
            nativeOpenTilesDatabase(regional.getAbsolutePath());
            nativeSetCamera(-26.1392, 28.2460, 11.0);
        }

        // Step 9: open the bundled OpenAIR airspace asset so the
        // engine can overlay airspaces on top of the tile map. The
        // asset path "/assets/ZA-airspaces.txt" is what
        // AAssetManager_open expects (after stripping the leading
        // "/assets/" prefix to get "ZA-airspaces.txt"). Called after
        // the tile database open so the airspaces overlay has a
        // camera frame to attach to.
        //
        // Step 9 / Task 6: the C++ side now also receives the
        // AssetManager so it can extract the bundled bytes via
        // AAssetManager_fromJava + AAssetManager_open (std::ifstream
        // cannot resolve the "/assets/" prefix).
        nativeOpenAirspacesDatabase(getAssets(), "/assets/ZA-airspaces.txt");

        // Step 10: open the bundled obstacles dataset. Same AAssetManager
        // pattern as the airspace open above.
        nativeOpenObstaclesDatabase(getAssets(), "/assets/ZA-obstacles.csv");

        // Step 11: open the bundled terrain dataset on a background thread
        // so the UI thread doesn't block while 252 HGT tiles (each 2.4 MiB)
        // parse + downsample. The spec calls for incremental load — the
        // overlay updates tile-by-tile as each one finishes.
        //
        // We marshal the post-load overlay refresh back to the UI thread
        // via runOnUiThread so refreshStatusOverlay() runs on the right looper.
        // Step 11 review M1: capture getAssets() to a local before the new
        // Thread lambda — getAssets() must run on the UI thread, and the
        // background-thread lambda below would otherwise call into the
        // AppCompatActivity from a worker thread.
        final AssetManager assets = getAssets();
        new Thread(() -> {
            nativeOpenTerrainDatabase(assets, "/assets/terrain");
            runOnUiThread(() -> refreshStatusOverlay());
        }).start();

        // Step 12 — location provider + ownship subscription. Asks for
        // ACCESS_FINE_LOCATION on first run; once granted, the
        // LocationProvider subscribes to GPS + network + compass. The
        // callback (onOwnshipFromGps) forwards each fix to the C++
        // engine via nativeSetOwnship.
        if (ContextCompat.checkSelfPermission(this,
                Manifest.permission.ACCESS_FINE_LOCATION)
                != PackageManager.PERMISSION_GRANTED) {
            ActivityCompat.requestPermissions(this,
                new String[]{Manifest.permission.ACCESS_FINE_LOCATION,
                             Manifest.permission.ACCESS_COARSE_LOCATION},
                REQ_LOCATION);
        } else {
            if (locationProvider == null) {
                locationProvider = new LocationProvider(this, this::onOwnshipFromGps);
            }
            locationProvider.onResume();
        }

        // Resume the GL render loop.
        if (binding != null && binding.mapGl != null) {
            binding.mapGl.onResume();
        }

        // 100 ms overlay refresh — camera state + frame stats.
        overlayHandler.removeCallbacks(overlayTick);
        overlayHandler.postDelayed(overlayTick, OVERLAY_REFRESH_MS);
    }

    @Override
    protected void onPause() {
        // Stop the overlay refresh before tearing down the GL surface.
        overlayHandler.removeCallbacks(overlayTick);

        // Pause the GL render loop.
        if (binding != null && binding.mapGl != null) {
            binding.mapGl.onPause();
        }

        // Step 9: release the bundled airspace source so its index is torn down
        // before we close the tile database. Mirrors the onResume open order.
        nativeCloseAirspacesDatabase();

        // Step 11: release the bundled terrain source so its ElevationProvider
        // cache is torn down before the obstacles/airspaces indexes.
        nativeCloseTerrainDatabase();

        // Step 10: release the bundled obstacles source so its index is
        // torn down before the airspaces index.
        nativeCloseObstaclesDatabase();

        // Release the bundled MBTiles so its file handle is freed.
        nativeCloseTilesDatabase();

        // Step 12 — tear down the LocationProvider so the GPS + compass
        // stop firing while the activity is paused, and clear the
        // ownship state so the chevron doesn't persist a stale fix
        // across the next resume.
        if (locationProvider != null) {
            locationProvider.onPause();
        }
        nativeSetOwnship(0.0, 0.0, 0.0, 0.0, false);

        super.onPause();
    }

    /**
     * Refresh the status overlay TextView with the live camera state,
     * airspace state, optional obstacle state, optional terrain state,
     * and frame-stats strings. Runs on the main thread (the Handler
     * posts to Looper.getMainLooper()).
     *
     * <p>The {@code obst:} line is only emitted when the obstacles
     * overlay actually has data loaded ({@code M total > 0}). When the
     * asset was never opened (or the engine reports zero obstacles),
     * the line is removed from the overlay so the status text stays at
     * the previous 3-line layout.
     *
     * <p>The {@code ter:} line is only emitted when the terrain
     * overlay has at least one tile loaded ({@code N >= 1}). When the
     * bundle was empty / unavailable, the line collapses out so the
     * overlay stays at its previous layout.
     */
    private void refreshStatusOverlay() {
        if (binding == null || binding.statusOverlay == null) return;
        final String cam      = nativeCameraState();
        final String air      = nativeAirspacesState();
        final String obst     = nativeObstaclesState();
        final String ter      = nativeTerrainState();
        final String stats    = nativeFrameStats();
        final String follow   = nativeFollowMode();
        final String orth     = nativeOrientationMode();
        final String own      = nativeOwnshipState();
        final boolean showObst = obstaclesLineVisible(obst);
        final boolean showTer  = terrainLineVisible(ter);
        binding.statusOverlay.setText(
            "cam: "    + cam   + "\n" +
            "air: "    + air   + "\n" +
            (showObst ? "obst: " + obst + "\n" : "") +
            (showTer  ? "ter: "  + ter  + "\n" : "") +
            "fs: "     + stats + "\n" +
            "follow: " + follow + "\n" +
            "orth: "   + orth   + "\n" +
            "own: "    + own);
    }

    /**
     * Decide whether the {@code obst:} status line should be rendered.
     * The line is shown only when the obstacle overlay has at least one
     * obstacle loaded. The native side returns
     * {@code "obstacles: N visible / M total"} on success or
     * {@code "engine-not-ready"} before GL init — both are inspected
     * here so the overlay collapses back to its 3-line layout until the
     * obstacle asset is loaded.
     */
    private static boolean obstaclesLineVisible(String obst) {
        if (obst == null) return false;
        final int slash = obst.lastIndexOf('/');
        if (slash < 0 || slash + 1 >= obst.length()) return false;
        // Skip the "total" word, then trim whitespace to land on the
        // numeric portion. Anything non-numeric (e.g. "engine-not-ready")
        // is treated as "do not show".
        int i = slash + 1;
        while (i < obst.length() && obst.charAt(i) == ' ') i++;
        final int start = i;
        while (i < obst.length() && Character.isDigit(obst.charAt(i))) i++;
        if (i == start) return false;
        try {
            return Integer.parseInt(obst.substring(start, i)) > 0;
        } catch (NumberFormatException ex) {
            return false;
        }
    }

    /**
     * Decide whether the {@code ter:} status line should be rendered.
     * The line is shown only when the terrain overlay has at least one
     * tile loaded. The native side returns
     * {@code "terrain: N tiles loaded"} on success or
     * {@code "engine-not-ready"} before GL init — both are inspected here.
     */
    private static boolean terrainLineVisible(String ter) {
        if (ter == null) return false;
        // The status string starts with "terrain: 0 tiles loaded" when
        // the bundle was empty / unavailable. We hide the line in that
        // case so the overlay collapses back to its previous layout.
        // Step 11 review M2: tighten to the exact "terrain: 0 " (with
        // trailing space) so a hypothetical "terrain: 00 ..." string
        // (or any other "terrain: 0<digit>" prefix) does not collapse.
        if (ter.startsWith("terrain: 0 ")) return false;
        if (ter.equals("engine-not-ready")) return false;
        return true;
    }

    // -------------------------------------------------------------------
    // Step 12 — ownship tracking helpers
    // -------------------------------------------------------------------

    /**
     * Bridge from the {@link LocationProvider} callback to the C++
     * engine. Called on the main thread by the
     * {@code LocationManager} when a new GPS fix arrives (or the
     * compass fires). Heading is -1.0 when unknown; valid is false
     * before the first fix and after {@link #onPause()} clears state.
     */
    private void onOwnshipFromGps(double lat, double lon, double headingDeg,
                                  double speedMps, boolean valid) {
        nativeSetOwnship(lat, lon, headingDeg, speedMps, valid);
    }

    /**
     * Handle the runtime permission response. On grant, lazily
     * construct the {@link LocationProvider} and subscribe; on deny,
     * just refresh the FOLLOW button label so the user sees
     * "[FOLLOW(noGPS)]".
     */
    @Override
    public void onRequestPermissionsResult(int requestCode,
                                           @NonNull String[] permissions,
                                           @NonNull int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_LOCATION) {
            boolean granted = grantResults.length > 0 &&
                    grantResults[0] == PackageManager.PERMISSION_GRANTED;
            if (granted) {
                if (locationProvider == null) {
                    locationProvider = new LocationProvider(this, this::onOwnshipFromGps);
                }
                locationProvider.onResume();
            }
            updateFollowButtonLabel();
        }
    }

    /**
     * Refresh the FOLLOW button label. When GPS permission has not been
     * granted, the button shows "[FOLLOW(noGPS)]" at 50% alpha and is
     * otherwise dormant. When permission is granted, the label flips
     * between "[FREE]" and "[FOLLOW]" based on {@link #followMode}.
     */
    private void updateFollowButtonLabel() {
        boolean hasGps = locationProvider != null && locationProvider.hasPermission();
        if (!hasGps) {
            binding.followButton.setText("[FOLLOW(noGPS)]");
            binding.followButton.setAlpha(0.5f);
        } else if (followMode == 0) {
            binding.followButton.setText("[FREE]");
            binding.followButton.setAlpha(1.0f);
        } else {
            binding.followButton.setText("[FOLLOW]");
            binding.followButton.setAlpha(1.0f);
        }
    }

    /**
     * Refresh the orientation button label. Flips between "[NORTH↑]"
     * (NorthUp) and "[HDG↑]" (HeadingUp) based on
     * {@link #orientationMode}.
     */
    private void updateOrientationButtonLabel() {
        binding.orientationButton.setText(orientationMode == 0 ? "[NORTH↑]" : "[HDG↑]");
    }

    /**
     * Native handshake declared in app/src/main/cpp/native-lib.cpp.
     * Returns a stable, machine-parseable string of the form
     * "AviationNavigationEngine/&lt;version&gt; M1-Handshake OK" so the
     * Java layer can confirm the native engine compiled and loaded.
     */
    public static native String nativeHandshake();

    /** M2: hand the C++ NetworkFetcher a global ref to the Java HttpClient. */
    public static native boolean nativeSetHttpClient(HttpClient client);

    /** M2: open a local MBTiles file as the offline store. */
    public static native boolean nativeOpenOfflineStore(String path);

    /** M2: open session_cache.db and start the eviction worker. */
    public static native boolean nativeOpenSessionCache(String path);

    /**
     * M2: fetch a tile. Returns null on miss at every routing level
     * (offline, session cache, network).
     */
    public static native byte[] nativeFetchTile(int z, int x, int y);

    /** M2: current session cache file size in bytes, or -1 if closed. */
    public static native long nativeGetCacheSize();

    /** M3: parse an OpenAir airspace file. Returns airspaces parsed. */
    public static native int nativeLoadOpenAir(String path);

    /** M3: parsed-airspace count. */
    public static native int nativeCountAirspaces();

    /** M3: parse the SACAA obstacle CSV and build the Quadtree. */
    public static native int nativeLoadObstacles(String path);

    /** M3: obstacle count after parsing. */
    public static native int nativeCountObstacles();

    /** M3: query obstacles within radiusKm of (lat, lon). */
    public static native int[] nativeQueryObstacles(double lat, double lon, double radiusKm);

    /** M3 / Step 4: triangulate the airspace at `index`; returns (lat, lon) float pairs. */
    public static native float[] nativeTriangulateAirspace(int index);

    /**
     * M2 / Step 5: batch-download every tile in [zMin, zMax] that intersects
     * the bounding box into a fresh .mbtiles container at outputPath.
     * Returns the number of tiles written, or a negative error code.
     * Convention: lat is north-positive (matches
     * {@code geometry::kSAFrame{-35, -22, 16, 33}} and the slippy inverse
     * projection).
     */
    public static native int nativeDownloadRegion(
        double minLat, double minLon,
        double maxLat, double maxLon,
        int zMin, int zMax,
        String outputPath);

    /** M4 / Step 6: load a NASADEM .hgt tile into the elevation cache. */
    public static native boolean nativeLoadHgt(String path);

    /**
     * M4 / Step 6: sample the elevation cache. Returns the bilinear-
     * interpolated ground elevation in meters, or NaN if the point is
     * outside every loaded tile. Lat is north-positive (matches
     * {@code geometry::kSAFrame{-35, -22, 16, 33}} and the slippy inverse
     * projection).
     */
    public static native double nativeQueryElevation(double lat, double lon);

    /**
     * Step 8: initialise the EGL/GL ES 3.00 context with the supplied
     * Java {@code android.view.Surface}. The C++ side calls
     * {@code ANativeWindow_fromSurface} to extract the {@code ANativeWindow*}.
     * Returns true on success. Called from MapRenderer.onSurfaceCreated.
     *
     * <p>Step 7 used the signature {@code (int, int, long)} with a
     * raw pointer cast; Step 8 / Task 8 switched to {@code (int, int, Surface)}
     * so the renderer passes the actual Surface jobject acquired from
     * {@code MapGLSurfaceView.getHolder().getSurface()}.
     */
    public static native boolean nativeInitGl(int width, int height, Surface surface);

    /** M5 / Step 7: resize the GL viewport. No-op if init failed. */
    public static native void nativeResizeGl(int width, int height);

    /**
     * M5 / Step 7: tear down the EGL/GL ES context.
     * Called from MapRenderer / onPause.
     */
    public static native void nativeShutdownGl();

    /**
     * M5 / Step 7: telemetry string of the form
     *   "frames=N totalMs=T lastMs=L lastDtMs=D allocCount=A"
     * or "engine-not-ready" if init failed.
     */
    public static native String nativeFrameStats();

    /**
     * Step 8: open the bundled MBTiles file as the engine's tile
     * source. Returns true on success. Called from onResume.
     */
    public static native boolean nativeOpenTilesDatabase(String path);

    /** Step 8: close the open MBTiles database. Called from onPause. */
    public static native void nativeCloseTilesDatabase();

    /**
     * Step 9: open the bundled OpenAIR airspace asset as the engine's
     * airspace overlay source. Returns true on success. Called from
     * onResume after {@link #nativeOpenTilesDatabase(String)}.
     *
     * <p>Step 9 / Task 6: the signature gained a leading
     * {@link AssetManager} parameter so the C++ side can read the
     * bundled asset via {@code AAssetManager_open} — the path is an
     * Android asset path (e.g. {@code "/assets/ZA-airspaces.txt"})
     * that {@code std::ifstream} cannot resolve. Java passes
     * {@code getAssets()} so the asset lives in the application APK.
     */
    public static native boolean nativeOpenAirspacesDatabase(AssetManager mgr, String path);

    /** Step 9: close the bundled airspace source. Called from onPause. */
    public static native void nativeCloseAirspacesDatabase();

    /**
     * Step 9: telemetry string for the airspaces overlay status line.
     * Format: "airspaces: N visible / M total" (or "engine-not-ready"
     * if the engine has not been initialized).
     */
    public static native String nativeAirspacesState();

    /**
     * Step 10: open the bundled SACAA obstacle CSV as the engine's
     * obstacles overlay source. Returns true on success. Called from
     * onResume after {@link #nativeOpenAirspacesDatabase(AssetManager, String)}.
     *
     * <p>Same AAssetManager pattern as {@code nativeOpenAirspacesDatabase}:
     * the C++ side extracts the asset bytes via
     * {@code AAssetManager_fromJava} + {@code AAssetManager_open} (because
     * {@code std::ifstream} cannot resolve the {@code /assets/} prefix).
     */
    public static native boolean nativeOpenObstaclesDatabase(
        AssetManager assetManager, String path);

    /** Step 10: close the open obstacle overlay source. Called from onPause. */
    public static native void nativeCloseObstaclesDatabase();

    /**
     * Step 10: telemetry string of the form
     *   "obstacles: N visible / M total"
     * or "engine-not-ready" if the engine has not been initialised.
     */
    public static native String nativeObstaclesState();

    /**
     * Step 11: open the bundled NASADEM HGT terrain directory. Walks
     * `path` (typically "/assets/terrain") and loads every *.hgt tile
     * into the engine's ElevationProvider cache. Returns true on success
     * if at least one tile loaded.
     */
    public static native boolean nativeOpenTerrainDatabase(
            AssetManager assetManager, String path);

    /** Step 11: release the bundled terrain source. */
    public static native void nativeCloseTerrainDatabase();

    /**
     * Step 11: telemetry string for the terrain overlay status line.
     * Format: "terrain: N tiles loaded".
     */
    public static native String nativeTerrainState();

    /**
     * Step 8: seed the engine's camera state. {@code lat} is
     * north-positive (project convention; matches
     * {@code geometry::kSAFrame{-35, -22, 16, 33}} and the slippy inverse
     * projection). {@code zoom} is clamped to {@code [kMinZoom, kMaxZoom]}.
     */
    public static native void nativeSetCamera(double lat, double lon, double zoom);

    /**
     * Step 8: append a 2D pan input event (in screen pixels). The
     * native side converts to lat/lon via the camera's pixel-to-degree
     * ratio. Called from MapGLSurfaceView's GestureDetector.
     */
    public static native void nativeEnqueueScroll(double dx, double dy);

    /**
     * Step 8: append a pinch-zoom input event. The native side clamps
     * the resulting zoom to {@code [kMinZoom, kMaxZoom]}. Called from
     * MapGLSurfaceView's ScaleGestureDetector.
     */
    public static native void nativeEnqueueScale(double factor);

    /**
     * Step 8: drive one engine frame (animation, input draining,
     * adaptive load). Called from MapRenderer.onDrawFrame.
     */
    public static native void nativeTick(double deltaMs);

    /**
     * Step 8: issue the visible-tile draw call. Called from
     * MapRenderer.onDrawFrame.
     */
    public static native void nativeDrawTiles();

    /**
     * Step 8: telemetry string for the status overlay. Format:
     *   "lat=... lon=... zoom=... vw=... vh=..."
     * Returns "engine-not-ready" if the engine has not been initialized.
     */
    public static native String nativeCameraState();

    // -------------------------------------------------------------------
    // Step 12 — ownship tracking surface
    // -------------------------------------------------------------------

    /**
     * Step 12: forward a new GPS/sensor reading to the C++ engine.
     * {@code lat} is north-positive (project convention). {@code headingDeg}
     * is in degrees, 0=N 90=E; -1.0 means unknown. {@code valid} is false
     * while the GPS has not yet produced a fix and on clear (paused).
     */
    public static native void nativeSetOwnship(double lat, double lon,
                                               double headingDeg, double speedMps,
                                               boolean valid);

    /**
     * Step 12: 0 = Off (FREE), 1 = Follow. Toggles the smooth camera
     * follow + off-screen snap. Called from the [FOLLOW]/[FREE] button.
     */
    public static native void nativeSetFollowMode(int mode);

    /**
     * Step 12: 0 = NorthUp, 1 = HeadingUp. Rotates the map so the
     * aircraft heading points up on screen. Called from the [HDG↑]/[NORTH↑] button.
     */
    public static native void nativeSetOrientationMode(int mode);

    /** Step 12: status string for the {@code own:} overlay line. */
    public static native String nativeOwnshipState();

    /** Step 12: status string for the {@code follow:} overlay line. */
    public static native String nativeFollowMode();

    /** Step 12: status string for the {@code orth:} overlay line. */
    public static native String nativeOrientationMode();
}
