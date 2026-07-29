package com.openflightp;

import androidx.annotation.NonNull;
import androidx.appcompat.app.AppCompatActivity;

import android.Manifest;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.content.res.AssetManager;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.widget.PopupMenu;
import android.widget.TextView;

import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;
import com.openflightp.databinding.ActivityMainBinding;
import com.openflightp.ui.Alert;
import com.openflightp.ui.AlertEvaluator;
import com.openflightp.ui.AlertStackView;
import com.openflightp.ui.AlertsSidePanel;
import com.openflightp.ui.AlertStore;
import com.openflightp.ui.BoundingBoxOverlayView;
import com.openflightp.ui.ConeOverlayView;
import com.openflightp.ui.DownloadListPanel;
import com.openflightp.ui.DownloadStore;
import com.openflightp.ui.FilterSidePanel;
import com.openflightp.ui.FlightPlanEditorPanel;
import com.openflightp.ui.FlightPlanListPanel;
import com.openflightp.ui.FlightPlanStore;
import com.openflightp.ui.KeySidePanel;
import com.openflightp.ui.LocationProvider;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

public class MainActivity extends AppCompatActivity {

    // Step 1 (M1) of build_plan.md: load the C++20 native engine. The
    // library name is defined in app/src/main/cpp/CMakeLists.txt as
    // `aviation_engine`.
    static {
        System.loadLibrary("aviation_engine");
    }

    private ActivityMainBinding binding;

    /** Cached root FrameLayout. ActivityMainBinding.inflate
     *  returns the root from {@code activity_main.xml} which is
     *  itself a FrameLayout; the side panels (Key / Filter /
     *  Download / Flight Plan / Alerts) all inflate into this
     *  same ViewGroup so they sit above the GL surface and the
     *  bbox / cone overlays. Cast once here so the panel
     *  factories don't have to repeat the cast. */
    private android.widget.FrameLayout rootContainer;

    /**
     * Key / legend side drawer. Lazily attached to the activity root
     * on first show. Owns its own inflated view; MainActivity just
     * delegates {@code showMainMenu}'s Key branch to it.
     */
    private KeySidePanel keyPanel;

    /**
     * Map Data / About side-drawer. Shows the per-source attribution
     * required by the upstream data licences (OSM, OpenFlightMaps,
     * SACAA). Lazily constructed on first show; the menu branch
     * {@code showMainMenu}'s Map Data item delegates to
     * {@link #showMapDataPanel()}.
     */
    private com.openflightp.ui.MapDataSidePanel mapDataPanel;

    /**
     * Filter side drawer. Same pattern as the Key panel — lazily
     * inflated on first show, each switch pushes a bit flip through
     * to the engine via the JNI surface declared below.
     */
    private FilterSidePanel filterPanel;
    private FlightPlanListPanel flightPlanListPanel;
    private FlightPlanEditorPanel flightPlanEditorPanel;
    private com.openflightp.ui.FlightPlanStore flightPlanStore;
    // Download list / store — mirror of the flight plan pair. The
    // store persists bbox entries as JSON under filesDir; the panel
    // is a right-anchored side-drawer that lists them with a single
    // swipe-revealed Delete action (no Edit). The active entry's
    // bbox is drawn as a green translucent rectangle on the map via
    // BoundingBoxOverlayView.
    private DownloadListPanel downloadListPanel;
    private DownloadStore downloadStore;

    /**
     * Alerts side-drawer + store + views. Lazily attached on the
     * first {@link #showAlertsPanel()} call so the cone / store
     * init cost isn't paid on every cold start. The store reads
     * the yellow/red thresholds from SharedPreferences on first
     * construction; the views are inflated by the layout system
     * (see {@code activity_main.xml}).
     */
    private AlertsSidePanel alertsPanel;
    private AlertStore      alertStore;
    private AlertStackView  alertStackView;
    private ConeOverlayView coneOverlayView;
    private AlertStackView.OwnshipStateLite lastOwnshipPose;

    /**
     * Singleton accessor for the active Activity. Set in onCreate after
     * the binding is inflated, cleared in onDestroy. {@code null} outside
     * the Activity's full lifetime, so callers must null-check. Used by
     * the static {@link #onAerodromeTap(float, float)} entry point
     * (which is called from {@code MapGLSurfaceView}, a non-Activity
     * View, and therefore has no implicit {@code this}).
     */
    private static MainActivity sInstance = null;
    private static Boolean sCrashHandlerInstalled = null;

    /** Returns the currently active Activity, or {@code null} if none. */
    public static MainActivity instance() {
        return sInstance;
    }

    /** File backing the bundled MBTiles database opened in onResume. */
    private File regional;

    /**
     * 100 ms overlay refresh loop. {@link #refreshStatusOverlay()} is
     * re-posted on the main-thread Handler so the status TextView shows
     * the live camera + frame-stats string without a per-frame UI cost.
     */
    private final Handler overlayHandler = new Handler(Looper.getMainLooper());

    private static final long OVERLAY_REFRESH_MS = 100L;

    // Last-known-location staleness threshold for the camera seed.
    // Cached fixes older than this are ignored to avoid snapping the
    // camera to a foreign location on first frame. The live
    // onLocationChanged callback will overwrite this with the real fix
    // via follow-mode within seconds, so the threshold only matters
    // for the first-frame visual.
    private static final long LAST_KNOWN_MAX_AGE_MS = 5L * 60L * 1000L;

    // Step 12 — ownship tracking lifecycle.
    private static final int REQ_LOCATION = 1001;
    private LocationProvider locationProvider;
    private int followMode = 0;       // 0 = Off (FREE), 1 = Follow
    private int orientationMode = 0;  // 0 = NorthUp, 1 = HeadingUp

    // Persisted across activity recreation (e.g. user backed HOME with
    // "don't keep activities" on, or the system killed us under memory
    // pressure). Without this, every resume starts at the default
    // lat/lon/zoom and loses the ownship pose. Written in onPause()
    // BEFORE nativeShutdownGl() so the values reflect the live state;
    // read in onCreate + reapplied after nativeInitGl completes.
    private static final String PREFS = "openflightp_state";
    private static final String K_CAM_LAT      = "camLat";
    private static final String K_CAM_LON      = "camLon";
    private static final String K_CAM_ZOOM     = "camZoom";
    private static final String K_OWN_VALID    = "ownValid";
    private static final String K_OWN_LAT      = "ownLat";
    private static final String K_OWN_LON      = "ownLon";
    private static final String K_OWN_HDG      = "ownHdg";
    private static final String K_OWN_SPD      = "ownSpd";
    private static final String K_OWN_ALT      = "ownAlt";
    private static final String K_FOLLOW_MODE  = "followMode";
    private static final String K_ORIENT_MODE  = "orientMode";
    // ponytail: workaround for first-run airspace fill bug (see memory
    // first-run-airspace-fill-unsolved.md). Triggers a one-shot
    // recreate() after the first permission grant so the airspace
    // overlay re-runs the initGl -> ensureGlBuffers path. Adds when the
    // root cause is identified and the workaround can be removed.
    private static final String K_FIRST_RUN_DONE = "firstRunDone";

    // Snapshot of last-known camera + ownship, loaded in onCreate from
    // SharedPreferences and re-applied to the engine once initGl has
    // finished. The `_` suffix distinguishes them from the live fields
    // the engine's own API writes to (cam_, ownshipState_).
    private boolean hasPersistedCamera_      = false;
    private float  persistedCameraLat_       = Float.NaN;
    private float  persistedCameraLon_       = Float.NaN;
    private float  persistedCameraZoom_      = Float.NaN;
    private boolean persistedOwnshipValid_   = false;
    private float  persistedOwnshipLat_      = 0.0f;
    private float  persistedOwnshipLon_      = 0.0f;
    private float  persistedOwnshipHdg_      = 0.0f;
    private float  persistedOwnshipSpd_      = 0.0f;
    private float  persistedOwnshipAlt_      = 0.0f;

    private final Runnable overlayTick = new Runnable() {
        @Override
        public void run() {
            refreshStatusOverlay();
            overlayHandler.postDelayed(this, OVERLAY_REFRESH_MS);
        }
    };

    // ---------------------------------------------------------------------
    // Step 13 — bounding-box selection for regional download
    // ---------------------------------------------------------------------

    /** Whether we are currently in bounding-box selection mode. */
    private boolean bboxSelectionActive = false;

    /** First corner of the drag in view-pixel coordinates. */
    private float bboxStartX = 0f;
    private float bboxStartY = 0f;

    /** Live bounding-box corners in view-pixel coordinates. */
    private float bboxCurrentX = 0f;
    private float bboxCurrentY = 0f;

    /** The confirmed output bounding box in geographic coordinates. */
    private double bboxMinLat = 0.0;
    private double bboxMaxLat = 0.0;
    private double bboxMinLon = 0.0;
    private double bboxMaxLon = 0.0;

    // ---------------------------------------------------------------------

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        // Pull persisted state (camera, ownship, follow/orientation)
        // BEFORE any JNI calls so the very first nativeSetCamera in
        // onResume uses the user's last position, not the default.
        // Persisted by onPause() before nativeShutdownGl().
        // No-op on first-ever launch (default SharedPreferences).
        final android.content.SharedPreferences prefs =
            getSharedPreferences(PREFS, MODE_PRIVATE);
        followMode      = prefs.getInt(K_FOLLOW_MODE, followMode);
        orientationMode = prefs.getInt(K_ORIENT_MODE, orientationMode);
        persistedOwnshipValid_ = prefs.getBoolean(K_OWN_VALID, false);
        persistedOwnshipLat_   = prefs.getFloat (K_OWN_LAT, 0.0f);
        persistedOwnshipLon_   = prefs.getFloat (K_OWN_LON, 0.0f);
        persistedOwnshipHdg_   = prefs.getFloat (K_OWN_HDG, 0.0f);
        persistedOwnshipSpd_   = prefs.getFloat (K_OWN_SPD, 0.0f);
        persistedOwnshipAlt_   = prefs.getFloat (K_OWN_ALT, 0.0f);
        persistedCameraLat_    = prefs.getFloat (K_CAM_LAT, Float.NaN);
        persistedCameraLon_    = prefs.getFloat (K_CAM_LON, Float.NaN);
        persistedCameraZoom_   = (float) prefs.getFloat (K_CAM_ZOOM, Float.NaN);
        hasPersistedCamera_    = !Float.isNaN(persistedCameraLat_)
                                && !Float.isNaN(persistedCameraLon_)
                                && !Float.isNaN(persistedCameraZoom_);
        android.util.Log.i("OpenFlightP",
            "onCreate persist read: camera=" + hasPersistedCamera_ +
            " lat=" + persistedCameraLat_ +
            " lon=" + persistedCameraLon_ +
            " zoom=" + persistedCameraZoom_ +
            " ownshipValid=" + persistedOwnshipValid_);

        sInstance = this;
        binding = ActivityMainBinding.inflate(getLayoutInflater());
        setContentView(binding.getRoot());
        rootContainer = (android.widget.FrameLayout) binding.getRoot();

        // Top-level crash logger. The default handler kills the
        // process before logcat sees anything, so a user-reported
        // crash often has no breadcrumb. This wraps the default
        // and prints the full stack trace to logcat under the
        // OpenFlightP tag before delegating, so we can find the
        // exact line that took the app down. Safe to install once
        // per process — re-installation is a no-op.
        if (sCrashHandlerInstalled == null) {
            final Thread.UncaughtExceptionHandler prev =
                Thread.getDefaultUncaughtExceptionHandler();
            Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
                android.util.Log.e("OpenFlightP",
                    "UNCAUGHT on " + t.getName() + ": " + e.getMessage(), e);
                if (prev != null) prev.uncaughtException(t, e);
            });
            sCrashHandlerInstalled = Boolean.TRUE;
        }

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
        // Push the defaults into the engine *now* so the first tick's
        // OwnshipTracker sees Follow + HeadingUp. Without this, the
        // engine stays Off/NorthUp until the user taps the buttons.
        nativeSetFollowMode(followMode);
        nativeSetOrientationMode(orientationMode);
        updateFollowButtonLabel();
        updateOrientationButtonLabel();

        // Top-right round menu button. Anchored above the GL surface
        // in a FrameLayout; on click shows a PopupMenu with the 5
        // nav items. Stubs log to logcat; real screens are wired in
        // their own follow-up commits. The button consumes its own
        // touch so the gesture never reaches MapGLSurfaceView.
        binding.menuButton.setOnClickListener(v -> showMainMenu(v));

        // Step 12 — request fine-location permission so the location
        // provider can be constructed. The runtime prompt is the only
        // way to get ACCESS_FINE_LOCATION on API 23+; without this call
        // onRequestPermissionsResult never fires and the user position
        // never reaches the engine. If permission was already granted
        // (e.g. install-restore), construct the provider immediately.
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.ACCESS_FINE_LOCATION)
                == PackageManager.PERMISSION_GRANTED) {
            if (locationProvider == null) {
                locationProvider = new LocationProvider(this, this::onOwnshipFromGps);
            }
            locationProvider.onResume();
        } else {
            ActivityCompat.requestPermissions(this,
                    new String[]{Manifest.permission.ACCESS_FINE_LOCATION},
                    REQ_LOCATION);
        }

        // Step 13 — Download Region button was removed from the layout.
        // The bboxSelectionActive / nativeScreenToLatLon surface is kept
        // so the selection flow can be re-wired later (e.g. a long-press
        // gesture) without a JNI change.

        // Wire the touch interceptor onto the MapGLSurfaceView so we can
        // intercept drag events while in bboxSelectionActive mode.
        binding.mapGl.setTouchInterceptor(this::onMapTouch);

        // Persistent green-bbox highlight uses a lat/lon -> screen
        // projector backed by the engine's Camera::worldToScreen via
        // nativeLatLonToScreen. The overlay's onDraw never blocks on
        // JNI — we re-project on every camera change (see
        // onMapCameraChanged) and cache the screen rect.
        binding.boundingBoxOverlay.setProjector((lat, lon) -> {
            final double[] ss = nativeLatLonToScreen(lat, lon);
            if (ss == null) return null;
            return new float[] { (float) ss[0], (float) ss[1] };
        });
        // Step 8 — wire the cone overlay + alert stack view children.
        // Both are inflated by the layout system; we cache them here
        // and register the projector on the cone so its 3 lat/lon
        // corners can be re-projected on every camera change.
        alertStackView = binding.alertStack;
        coneOverlayView = binding.coneOverlay;
        if (coneOverlayView != null) {
            coneOverlayView.setProjector(new ConeOverlayView.Projector() {
                @Override public float[] project(double lat, double lon) {
                    // Cone-only isotropic path: rotates the slippy
                    // delta before per-axis aspect so the cone
                    // triangle stays isoceles on portrait viewports.
                    // BoundingBoxOverlayView above deliberately
                    // keeps the standard nativeLatLonToScreen path
                    // — its bbox is axis-aligned and not
                    // rotationally symmetric around the camera
                    // centre, so the asymmetry wasn't visible.
                    final double[] ss = nativeLatLonToScreenIsotropic(lat, lon);
                    if (ss == null) return null;
                    return new float[] { (float) ss[0], (float) ss[1] };
                }
            });
        }
        // Ensure the persistent-bbox cache is in sync with the
        // current download state. Eagerly create the store so the
        // cold-start case (saved active download before any list
        // open) shows the green highlight immediately.
        ensureDownloadStore();
        updatePersistentBbox();

        // Eagerly create the AlertStore so the alerts pipeline is
        // live from the very first 100 ms overlay tick. Without
        // this, tickAlerts() was gated on `alertStore != null` and
        // silently no-op'd until the user opened the Alerts side
        // panel — which was the only path that triggered the lazy
        // init via AlertsSidePanel.refreshValues() ->
        // main.alertStore(). Constructor cost is one
        // SharedPreferences lookup (in-memory cache hit), so the
        // earlier lazy deferral was premature optimisation that
        // fought the user's expectation of "alerts active from app
        // start". Mirrors ensureDownloadStore / ensureFlightPlanStore.
        alertStore();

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
        // Wire both the global tile provider and the engine's internal
        // tileProvider_ to the offline + session + network backends.
        // Note: if called in onCreate (before initGl), glState_ is null
        // and only the global g_tileProvider gets wired.
        nativeSetTileBackends();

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
        // (minLat, minLon, maxLat, maxLon) order — see nativeDownloadRegion JNI.
        int dl = nativeDownloadRegion(-26.5, 27.0, -26.0, 28.5, 5, 5,
                                      regional.getAbsolutePath());
        tv.append("  dl=" + dl);

        // The MapGLSurfaceView / MapRenderer now own the GL init/draw
        // lifecycle. The M5 smoke probe (nativeInitGl(640, 480, 0L),
        // nativeDrawTestTriangle, nativeFrameStats) has been removed —
        // Step 8 replaces it with the live render path.
    }

    // ---------------------------------------------------------------------
    // Step 13 — bounding-box touch handling
    // ---------------------------------------------------------------------

    /**
     * Touch interceptor for the MapGLSurfaceView.
     * When bboxSelectionActive, consumes ACTION_DOWN / ACTION_MOVE /
     * ACTION_UP to track the drag and update the overlay.
     * Returns true to consume the event while in selection mode.
     */
    private boolean onMapTouch(View v, MotionEvent event) {
        if (!bboxSelectionActive) return false; // let it through to GL

        final int action = event.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                bboxStartX = event.getX();
                bboxStartY = event.getY();
                bboxCurrentX = bboxStartX;
                bboxCurrentY = bboxStartY;
                binding.boundingBoxOverlay.setSelection(
                        bboxStartX, bboxStartY, bboxCurrentX, bboxCurrentY);
                updateBboxLabel();
                return true; // consume
            }
            case MotionEvent.ACTION_MOVE: {
                bboxCurrentX = event.getX();
                bboxCurrentY = event.getY();
                binding.boundingBoxOverlay.setSelection(
                        bboxStartX, bboxStartY, bboxCurrentX, bboxCurrentY);
                updateBboxLabel();
                return true;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL: {
                bboxCurrentX = event.getX();
                bboxCurrentY = event.getY();
                binding.boundingBoxOverlay.setSelection(
                        bboxStartX, bboxStartY, bboxCurrentX, bboxCurrentY);
                updateBboxLabel();
                // Convert corners to lat/lon and download.
                final double[] corner1 = nativeScreenToLatLon(
                        (double) bboxStartX, (double) bboxStartY);
                final double[] corner2 = nativeScreenToLatLon(
                        (double) bboxCurrentX, (double) bboxCurrentY);
                if (corner1 != null && corner2 != null) {
                    final double lat1 = corner1[0];
                    final double lon1 = corner1[1];
                    final double lat2 = corner2[0];
                    final double lon2 = corner2[1];
                    bboxMinLat = Math.min(lat1, lat2);
                    bboxMaxLat = Math.max(lat1, lat2);
                    bboxMinLon = Math.min(lon1, lon2);
                    bboxMaxLon = Math.max(lon1, lon2);
                    // Clamp to South African bounds (project scope).
                    if (bboxMinLat < -35.0) bboxMinLat = -35.0;
                    if (bboxMaxLat > -22.0) bboxMaxLat = -22.0;
                    if (bboxMinLon <  16.0) bboxMinLon =  16.0;
                    if (bboxMaxLon >  33.0) bboxMaxLon =  33.0;
                    // Exit selection mode and clear the dashed drag
                    // overlay. The new download is saved into
                    // DownloadStore and the active bbox is drawn as
                    // the green persistent highlight from this point.
                    bboxSelectionActive = false;
                    binding.boundingBoxOverlay.setActive(false);
                    binding.boundingBoxOverlay.clearSelection();
                    final double fMinLat = bboxMinLat;
                    final double fMaxLat = bboxMaxLat;
                    final double fMinLon = bboxMinLon;
                    final double fMaxLon = bboxMaxLon;
                    final File targetFile = new File(getFilesDir(),
                            "region_" + System.currentTimeMillis() + ".mbtiles");
                    // Save the new entry into the store FIRST so the
                    // active-id is set before we kick the download —
                    // the list panel reads the store on refresh, and
                    // the green highlight needs the active bbox
                    // immediately (even if the network download
                    // hasn't started yet).
                    ensureDownloadStore();
                    final int newId = downloadStore.create(
                            null, // default name "Download N"
                            fMinLat, fMinLon, fMaxLat, fMaxLon,
                            7, 11,
                            targetFile.getName());
                    onActiveDownloadChanged();
                    if (downloadListPanel != null) {
                        downloadListPanel.refresh();
                    }
                    new Thread(() -> {
                        // Download zoom 7..11 (regional coverage).
                        int n = nativeDownloadRegion(
                                fMinLat, fMinLon, fMaxLat, fMaxLon,
                                7, 11,
                                targetFile.getAbsolutePath());
                        // No on-screen label — download button was removed.
                        final int downloaded = n;
                        runOnUiThread(() -> {
                            // Keep the overlay's download count in logcat
                            // so the dev still sees it. (No UI surface.)
                            android.util.Log.i("OpenFlightP",
                                    "region download: " + downloaded + " tiles");
                        });
                    }).start();
                }
                return true;
            }
            default:
                return false;
        }
    }

    /**
     * Update the bbox label with live corner coordinates as the user drags.
     * Label view was removed with the Download Region button — kept as a
     * no-op so callers in onMapTouch still compile.
     */
    private void updateBboxLabel() {
        // ponytail: no on-screen label surface anymore; the download count
        // is logged to logcat when the selection is released.
    }

    // ---------------------------------------------------------------------
    // End Step 13
    // ---------------------------------------------------------------------

    // ---------------------------------------------------------------------
    // Phase 2 — tap-to-inspect aerodrome / helistop
    // ---------------------------------------------------------------------

    /**
     * Called from {@code MapGLSurfaceView.onSingleTapConfirmed} with the
     * raw screen pixel coordinates of the tap. Forwards to
     * {@code nativeOnMapTap} which inverse-projects the tap to lat/lon
     * (under the same {@code cameraMutex_} the JNI cameraState path
     * already uses) and hit-tests the aerodrome Quadtree within a 40 px
     * radius. On hit, the JNI returns a pipe-delimited
     * {@code "ICAO|NAME|LAT|LON|TYPE|ELEVFT"} string; on miss it returns
     * {@code null} and we hide the card.
     *
     * <p>Run on the UI thread (the framework's GestureDetector delivers
     * onSingleTapConfirmed on the main looper).
     */
    public static void onAerodromeTap(float sx, float sy) {
        if (instance() == null) return;
        instance().handleAerodromeTap(sx, sy);
    }

    /**
     * Phase E — navaid (VOR / DME / NDB) tap dispatcher. Called from
     * {@code MapGLSurfaceView.onSingleTapConfirmed} BEFORE
     * {@link #onAerodromeTap(float, float)} so a tap on a navaid
     * shows the navaid card and hides the aerodrome card (and vice
     * versa). Forwards to {@code nativeOnNavaidTap} which hits the
     * navaid Quadtree within a 40 px radius and returns a pipe-
     * delimited "IDENT|NAME|FREQ_KHZ|LAT|LON|TYPE" string, or null
     * on miss.
     */
    public static void onNavaidTap(float sx, float sy) {
        if (instance() == null) return;
        instance().handleNavaidTap(sx, sy);
    }

    /**
     * Parse the pipe-delimited navaid tap result and populate the
     * five {@code TextView}s in {@code navaid_card}, or hide the card
     * on miss / engine-not-ready. Format is fixed at the JNI side:
     * <pre>IDENT|NAME|FREQ_KHZ|LAT|LON|TYPE</pre>
     * The frequency is rendered as {@code "115.20 MHz"} for VOR/DME
     * (FREQ_KHZ >= 100000, e.g. 115200 for JSV at 115.2 MHz) or
     * {@code "345.0 kHz"} for NDB (FREQ_KHZ < 100000).
     */
    private void handleNavaidTap(float sx, float sy) {
        if (binding == null || binding.navaidCard == null) return;
        final String result = nativeOnNavaidTap((double) sx, (double) sy);
        if (result == null || result.isEmpty()) {
            binding.navaidCard.setVisibility(View.GONE);
            return;
        }
        final String[] parts = result.split("\\|", -1);
        if (parts.length < 6) {
            binding.navaidCard.setVisibility(View.GONE);
            return;
        }
        final String ident = parts[0].trim();
        final String name  = parts[1].trim();
        final String freqS = parts[2].trim();
        final String lat   = parts[3].trim();
        final String lon   = parts[4].trim();
        final String type  = parts[5].trim();

        // Format the frequency. VOR/DME: kHz -> "115.20 MHz" (one
        // decimal of MHz). NDB: kHz -> "345.0 kHz" (no unit
        // conversion). Anything < 100 kHz is treated as an NDB-style
        // kHz value; >= 100 kHz is VOR-style MHz*1000.
        final String freqStr;
        int freqKhz = 0;
        try { freqKhz = Integer.parseInt(freqS); } catch (NumberFormatException ignored) {}
        if (freqKhz >= 100000) {
            // VOR / DME / TACAN: 115200 -> "115.20 MHz".
            final double mhz = freqKhz / 1000.0;
            freqStr = String.format(java.util.Locale.US, "%.2f MHz", mhz);
        } else {
            // NDB: 345 -> "345.0 kHz".
            freqStr = freqKhz + " kHz";
        }

        binding.navaidName.setText(name.isEmpty() ? "—" : name);
        binding.navaidIdent.setText(ident.isEmpty() ? "—" : ident);
        binding.navaidFreq.setText(freqStr);
        binding.navaidCoords.setText(lat + ", " + lon);
        binding.navaidMeta.setText(type);
        binding.navaidCard.setVisibility(View.VISIBLE);
    }

    /**
     * Parse the pipe-delimited tap result and populate the four
     * {@code TextView}s in {@code aerodrome_card}, or hide the card on
     * miss / engine-not-ready. Format is fixed at the JNI side:
     * <pre>ICAO|NAME|LAT|LON|TYPE|ELEVFT</pre>
     * Fields are sanitised (truncated to the layout's display width,
     * with leading / trailing whitespace stripped) before assignment.
     */
    private void handleAerodromeTap(float sx, float sy) {
        if (binding == null || binding.aerodromeCard == null) return;
        final String result = nativeOnMapTap((double) sx, (double) sy);
        if (result == null || result.isEmpty()) {
            binding.aerodromeCard.setVisibility(View.GONE);
            return;
        }
        final String[] parts = result.split("\\|", -1);
        if (parts.length < 6) {
            binding.aerodromeCard.setVisibility(View.GONE);
            return;
        }
        final String icao = parts[0].trim();
        final String name = parts[1].trim();
        final String lat  = parts[2].trim();
        final String lon  = parts[3].trim();
        final String type = parts[4].trim();
        final String elev = parts[5].trim();

        // 47-char name + 4-char ICAO comfortably fit the layout;
        // 7-char lat/lon pair fits on one line as "lat, lon".
        binding.aerodromeName.setText(name.isEmpty() ? "—" : name);
        binding.aerodromeIcao.setText(icao.isEmpty() ? "—" : icao);
        binding.aerodromeCoords.setText(lat + ", " + lon);
        binding.aerodromeMeta.setText(type + " • elev " + elev + " ft");
        binding.aerodromeCard.setVisibility(View.VISIBLE);
    }

    // ---------------------------------------------------------------------
    // End Phase 2
    // ---------------------------------------------------------------------

    @Override
    protected void onDestroy() {
        // Clear the static accessor BEFORE the binding is GC'd. After
        // this point onAerodromeTap is a no-op even if a stray tap
        // event lands on the GLSurfaceView during teardown.
        sInstance = null;
        super.onDestroy();
    }

    @Override
    protected void onResume() {
        super.onResume();

        // Step 8: seed the camera. Priority:
        //   1. persisted camera — user has used the app, restore last view.
        //   2. fresh last-known GPS fix — first run, snap to user location.
        //   3. default south-africa — no signal, fall back.
        // The seed runs via the JNI call below BEFORE mapGl.onResume()
        // so the pending-camera cache inside Engine::initGl() picks it up.
        double seedLat, seedLon, seedZoom;
        String seedSource;
        if (hasPersistedCamera_) {
            seedLat = (double) persistedCameraLat_;
            seedLon = (double) persistedCameraLon_;
            seedZoom = (double) persistedCameraZoom_;
            seedSource = "persisted";
        } else {
            double[] gps = tryLastKnownLocation();
            if (gps != null) {
                seedLat = gps[0];
                seedLon = gps[1];
                seedZoom = 12.0;
                seedSource = "lastKnown";
            } else {
                seedLat = -30.5595;
                seedLon = 22.9375;
                seedZoom = 12.0;
                seedSource = "default";
            }
        }
        nativeSetCamera(seedLat, seedLon, seedZoom);
        android.util.Log.i("OpenFlightP",
            "onResume camera seed: src=" + seedSource +
            " lat=" + seedLat + " lon=" + seedLon + " zoom=" + seedZoom);

        // Restore the persisted ownship pose (if any) so the engine's
        // first tick after resume shows the same position, heading,
        // speed, altitude as before. The location provider's
        // onLocationChanged callbacks will overwrite this with the
        // next real GPS fix; until then it gives the user a stable
        // ownship icon at the saved position rather than the default
        // (0, 0, invalid).
        if (persistedOwnshipValid_) {
            nativeSetOwnship(
                (double) persistedOwnshipLat_,
                (double) persistedOwnshipLon_,
                (double) persistedOwnshipHdg_,
                (double) persistedOwnshipSpd_,
                true);
            nativeSetOwnshipAltitude((double) persistedOwnshipAlt_);
        }

        // Note: we do NOT call nativeOpenTilesDatabase here. The bundled
        // regional_smoke.mbtiles is empty (created in onCreate but never
        // populated). If present, openTilesDatabase would REPLACE the
        // tileProvider_'s routing (offline-only, no session cache, no
        // network) and every tile would miss — causing a black screen.
        // The session cache + network routing established in onCreate
        // (nativeOpenOfflineStore + nativeOpenSessionCache + nativeSetHttpClient)
        // remains intact and tiles are fetched from the network on demand.

        // Resume the GL render loop and wait for nativeInitGl to complete.
        // mapGl.onResume() schedules onSurfaceCreated (which calls nativeInitGl)
        // on the GL thread. We block here until the GL thread calls
        // onNativeInitGlReturned(), guaranteeing glState_ is valid before
        // we call any JNI method that dereferences it.
        //
        // resetInitLatch() replaces the (possibly already-counted-down)
        // latch from a previous onResume cycle with a fresh one, so the
        // second-and-later onResume calls correctly wait for the new
        // GL init instead of returning immediately from a stale latch.
        if (binding != null && binding.mapGl != null) {
            binding.mapGl.onResume();
            try {
                binding.mapGl.resetInitLatch().await(5, TimeUnit.SECONDS);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }

        // Now glState_ is guaranteed to be valid — safe to call any
        // engine method that needs it. setTileBackends is idempotent
        // if the engine already attached the backends during initGl's
        // pending-camera-apply block (it doesn't, but the call is
        // harmless on re-entry).
        nativeSetTileBackends();
        nativeOpenAirspacesDatabase(getAssets(), "/assets/ZA-airspaces.txt");
        // Open obstacles on a worker thread. The 10.6 MB SACAA CSV
        // takes ~2 s to parse; doing it here (off the GL thread and
        // off the UI thread) means the engine's first tick can do
        // just the fast Quadtree insert instead of the full
        // text->parse->index pipeline. It also means a surface-
        // lifecycle event firing during the load cannot preempt
        // the parse and leave the obstacle store empty.
        new Thread(() -> {
            final boolean ok = nativeOpenObstaclesDatabaseAsync(
                getAssets(), "/assets/ZA-obstacles.csv");
            runOnUiThread(() -> refreshStatusOverlay());
        }, "obstacle-loader").start();

        // Phase 2 — aerodrome / helistop overlay. The CSV is small
        // (~30 KB for 461 records) but the parse still happens on a
        // worker so the UI thread is never blocked. The store becomes
        // visible to the renderer the moment the worker calls
        // openAerodromesDatabaseFromRecords, after which the next
        // tick draws the markers and refreshStatusOverlay shows the
        // "aero: N/M" line.
        new Thread(() -> {
            nativeOpenAerodromesDatabaseAsync(
                getAssets(), "/assets/ZA-aerodromes.csv");
            runOnUiThread(() -> refreshStatusOverlay());
        }, "aerodrome-loader").start();

        // Phase E — navaid (VOR / DME / NDB) overlay. The CSV is
        // small (~3 KB for 53 records) but the parse still happens
        // on a worker so the UI thread is never blocked. The store
        // becomes visible to the renderer the moment the worker
        // calls openNavaidsDatabaseFromText, after which the next
        // tick draws the compass roses and refreshStatusOverlay
        // shows the "nav: N/M" line.
        new Thread(() -> {
            nativeOpenNavaidsDatabaseAsync(
                getAssets(), "/assets/ZA-navaids.csv");
            runOnUiThread(() -> refreshStatusOverlay());
        }, "navaid-loader").start();

        // Phase 2 follow-up — SDF font for aerodrome labels. The
        // 262144-byte asset is read on a worker thread so the UI is
        // never blocked; the engine caches the bytes and uploads to
        // GL on the next frame. Independent of the aerodrome CSV
        // load so a slow SDF read can't delay the marker overlay.
        new Thread(() -> {
            nativeOpenSdfAtlas(
                getAssets(), "/assets/sdf_atlas.bin");
        }, "sdf-atlas-loader").start();

        // Step 12 (resumed) — ownship icon (textured quad). Loaded
        // off the GL thread; the engine caches the bytes and
        // decodes + uploads to GL on the next frame.
        new Thread(() -> {
            nativeSetOwnshipIcon(
                getAssets(), "/assets/ownship_icon.png");
        }, "ownship-icon-loader").start();

        // Step 12 — location provider + ownship subscription.
        overlayHandler.removeCallbacks(overlayTick);
        overlayHandler.postDelayed(overlayTick, OVERLAY_REFRESH_MS);
    }

    @Override
    protected void onPause() {
        overlayHandler.removeCallbacks(overlayTick);

        // Persist the live camera + ownship BEFORE shutting down GL
        // so the next onResume (which may be a fresh activity after
        // the system killed this one under memory pressure) can
        // rebuild the same view. We parse the same state strings the
        // status overlay uses — no new JNI exports needed.
        //
        // The ownship state is captured here from the live engine so
        // a full app kill (low-memory, user swipes away) can restore
        // the chevron on the next cold launch. We do NOT zero the
        // engine's ownship state here — on HOME→resume the next
        // onResume must read the still-live state, not start over.
        // The species-of-cold-start that needs the (0,0,invalid) reset
        // is handled by the system killing the process, which naturally
        // discards the in-memory state.
        final String camStr = nativeCameraState();
        final String ownStr = nativeOwnshipState();
        savePersistedState(camStr, ownStr);
        android.util.Log.i("OpenFlightP",
            "persist: camStr=[" + camStr + "] ownStr=[" + ownStr + "]");

        // Tear down the GL context cache BEFORE closing the overlay
        // stores. The renderers' GL handles belong to the EGL context
        // that the framework is about to destroy; calling shutdownGl
        // here walks each renderer and zeros those handles so the
        // next initGl re-uploads against the new EGL context. Without
        // this call, the renderers silently keep stale handles and
        // every frame after resume renders black.
        nativeShutdownGl();

        if (binding != null && binding.mapGl != null) {
            binding.mapGl.onPause();
        }

        nativeCloseAirspacesDatabase();
        nativeCloseObstaclesDatabase();
        nativeCloseAerodromesDatabase();
        nativeCloseNavaidsDatabase();
        nativeCloseSdfAtlas();
        nativeCloseOwnshipIcon();
        nativeCloseTilesDatabase();

        if (locationProvider != null) {
            locationProvider.onPause();
        }

        super.onPause();
    }

    private void refreshStatusOverlay() {
        if (binding == null || binding.statusOverlay == null) return;
        final String cam      = nativeCameraState();
        final String air      = nativeAirspacesState();
        final String obst     = nativeObstaclesState();
        final String aero     = nativeAerodromesState();
        final String nav      = nativeNavaidsState();
        final String stats    = nativeFrameStats();
        final String follow   = nativeFollowMode();
        final String orth     = nativeOrientationMode();
        final String own      = nativeOwnshipState();
        final boolean showObst = obstaclesLineVisible(obst);
        final boolean showAero = aerodromesLineVisible(aero);
        final boolean showNav  = navaidsLineVisible(nav);
        // Step 8 — drive the alerts pipeline off the same 100 ms
        // tick that the status overlay already runs on. The
        // alertStore is now eagerly created in onCreate (see
        // alertStore() near ensureDownloadStore), so this gate is
        // defensive: tickAlerts() itself still null-checks and
        // returns cleanly if the store hasn't been initialised for
        // any reason (e.g. a future refactor moves the eager init).
        if (alertStore != null) {
            tickAlerts();
        }
        binding.statusOverlay.setText(
            "cam: "    + cam   + "\n" +
            "air: "    + air   + "\n" +
            (showObst ? "obst: " + obst + "\n" : "") +
            (showAero ? "aero: " + aero + "\n" : "") +
            (showNav  ? "nav: "  + nav  + "\n" : "") +
            "fs: "     + stats + "\n" +
            "follow: " + follow + "\n" +
            "orth: "   + orth   + "\n" +
            "own: "    + own);
    }

    /**
     * Mirrors {@link #obstaclesLineVisible}: the C++ state string is
     * "aerodromes: N visible / M total" (or "engine-not-ready"). The
     * line is shown only when the total count M is &gt; 0, so the
     * overlay stays uncluttered until the worker thread has loaded
     * the CSV.
     */
    private static boolean aerodromesLineVisible(String aero) {
        if (aero == null) return false;
        if (aero.equals("engine-not-ready")) return false;
        // Find "total" and read the integer that follows.
        final int idx = aero.lastIndexOf("total");
        if (idx < 0) return false;
        int i = idx;
        // Skip "total" then any whitespace / "=" / ":" delimiter.
        i += 5;
        while (i < aero.length() && !Character.isDigit(aero.charAt(i))) i++;
        final int start = i;
        while (i < aero.length() && Character.isDigit(aero.charAt(i))) i++;
        if (i == start) return false;
        try {
            return Integer.parseInt(aero.substring(start, i)) > 0;
        } catch (NumberFormatException ex) {
            return false;
        }
    }

    /**
     * Mirrors {@link #aerodromesLineVisible}: the C++ state string is
     * "navaids: N visible / M total" (or "engine-not-ready"). The
     * line is shown only when the total count M is &gt; 0, so the
     * overlay stays uncluttered until the worker thread has loaded
     * the CSV.
     */
    private static boolean navaidsLineVisible(String nav) {
        if (nav == null) return false;
        if (nav.equals("engine-not-ready")) return false;
        final int idx = nav.lastIndexOf("total");
        if (idx < 0) return false;
        int i = idx + 5;
        while (i < nav.length() && !Character.isDigit(nav.charAt(i))) i++;
        final int start = i;
        while (i < nav.length() && Character.isDigit(nav.charAt(i))) i++;
        if (i == start) return false;
        try {
            return Integer.parseInt(nav.substring(start, i)) > 0;
        } catch (NumberFormatException ex) {
            return false;
        }
    }

    private static boolean obstaclesLineVisible(String obst) {
        if (obst == null) return false;
        final int slash = obst.lastIndexOf('/');
        if (slash < 0 || slash + 1 >= obst.length()) return false;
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
     * Synchronous lookup of the OS's cached GPS fix. Returns {lat, lon}
     * if a fresh (within LAST_KNOWN_MAX_AGE_MS) fix is available and
     * permission is granted, otherwise null. Tries GPS first, then
     * NETWORK. null is the signal to fall back to the default camera.
     */
    private double[] tryLastKnownLocation() {
        if (locationProvider == null || !locationProvider.hasPermission()) {
            return null;
        }
        android.location.LocationManager lm =
            (android.location.LocationManager) getSystemService(LOCATION_SERVICE);
        if (lm == null) return null;
        try {
            long now = System.currentTimeMillis();
            for (String provider : new String[] {
                    android.location.LocationManager.GPS_PROVIDER,
                    android.location.LocationManager.NETWORK_PROVIDER }) {
                android.location.Location loc = lm.getLastKnownLocation(provider);
                if (loc == null) continue;
                if (now - loc.getTime() > LAST_KNOWN_MAX_AGE_MS) continue;
                return new double[] { loc.getLatitude(), loc.getLongitude() };
            }
        } catch (SecurityException ignored) {
            // permission revoked between hasPermission() and now; fall back.
        }
        return null;
    }

    private void onOwnshipFromGps(double lat, double lon, double headingDeg,
                                  double speedMps, double altitudeMSLFt,
                                  boolean valid) {
        nativeSetOwnship(lat, lon, headingDeg, speedMps, valid);
        // Altitude feeds the alerts pipeline's clearance math
        // (ownship.altitudeMSL - obstacle.heightMSL). Without
        // this call the alt stays at 0.0 and every in-cone
        // obstacle fires RED.
        nativeSetOwnshipAltitude(altitudeMSLFt);
    }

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
                // Sync the engine's mode to the field defaults; without
                // this the engine stays Off/NorthUp until the user taps
                // a button, even though followMode/orientationMode are 1.
                nativeSetFollowMode(followMode);
                nativeSetOrientationMode(orientationMode);

                // First-run airspace fill workaround (re-applied).
                // The root cause is still unfixed in C++; this is the
                // empirically-working workaround: schedule a recreate()
                // to re-run the airspace initGl path so the overlay
                // programs link against a fresh EGL context that is
                // happy to render. Guard: call nativeShutdownGl()
                // BEFORE recreate() so the GL thread terminates
                // cleanly before activity destruction — without this
                // the GL thread fires one more frame between the
                // recreate() schedule and onPause, dereferencing a
                // half-deleted tileCache_ and SIGSEGV-ing. The
                // K_FIRST_RUN_DONE flag ensures the workaround runs at
                // most once per fresh install.
                android.content.SharedPreferences prefs =
                        getSharedPreferences(PREFS, MODE_PRIVATE);
                if (!prefs.getBoolean(K_FIRST_RUN_DONE, false)) {
                    prefs.edit().putBoolean(K_FIRST_RUN_DONE, true).apply();
                    try {
                        nativeShutdownGl();
                    } catch (Throwable t) {
                        // ponytail: GL already torn down by onPause;
                        // recreate() will still proceed and rebuild.
                    }
                    recreate();
                }
            }
            updateFollowButtonLabel();
        }
    }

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

    private void updateOrientationButtonLabel() {
        binding.orientationButton.setText(orientationMode == 0 ? "[NORTH↑]" : "[HDG↑]");
    }

    /**
     * Capture the live camera + ownship state into the persisted
     * SharedPreferences slot, mirroring the format the
     * {@link #onCreate(Bundle) onCreate} read uses. Called from
     * {@link #onPause()} before the GL context dies (so the values
     * still reflect the user's actual view, not the default).
     *
     * <p>Camera format from {@code nativeCameraState()}:
     * {@code "lat=%.4f lon=%.4f zoom=%.2f vw=%u vh=%u"} (or
     * {@code "engine-not-ready"}).
     *
     * <p>Ownship format from {@code nativeOwnshipState()}:
     * {@code "ownship: %.4f, %.4f  hd=DDD.D°  sp=DDDD.Dm/s  alt=AAAAAAA.Aft"}
     * or {@code "ownship: 0.0000, 0.0000  hd=0.0°  sp=0.0m/s  alt=0.0ft"}
     * for the freshly-reset state. We treat valid=false whenever the
     * lat == 0 AND lon == 0 (the cluster clear-block at the bottom of
     * onPause always emits those exact values) so the next onResume
     * skips the JNI ownship-write and lets the GPS provider fill in
     * the first real fix instead.
     */
    private void savePersistedState(String camStr, String ownStr) {
        if (camStr == null || ownStr == null) return;
        android.content.SharedPreferences prefs =
            getSharedPreferences(PREFS, MODE_PRIVATE);
        android.content.SharedPreferences.Editor ed = prefs.edit();

        // ---- Camera ----
        // "lat=-30.5595 lon=22.9375 zoom=10.00 vw=1080 vh=2200"
        if (!camStr.equals("engine-not-ready")) {
            try {
                final float lat  = parseTaggedFloat(camStr, "lat=");
                final float lon  = parseTaggedFloat(camStr, "lon=");
                final float zoom = parseTaggedFloat(camStr, "zoom=");
                if (!Float.isNaN(lat) && !Float.isNaN(lon) &&
                    !Float.isNaN(zoom)) {
                    ed.putFloat(K_CAM_LAT,  lat);
                    ed.putFloat(K_CAM_LON,  lon);
                    ed.putFloat(K_CAM_ZOOM, zoom);
                    android.util.Log.i("OpenFlightP",
                        "persist: camera saved lat=" + lat +
                        " lon=" + lon + " zoom=" + zoom);
                } else {
                    android.util.Log.w("OpenFlightP",
                        "persist: camera NOT saved (parse failed) " +
                        "lat=" + lat + " lon=" + lon + " zoom=" + zoom);
                }
            } catch (RuntimeException ignored) {
                // Malformed camera string — leave the prior persisted
                // camera alone so the next onResume still falls back
                // to the (last-good) values from the previous save.
            }
        }

        // ---- Ownship ----
        // "ownship: -30.5595, 22.9375  hd=120.0°  sp=22.5m/s  alt=4500.0ft"
        // vs the freshly-reset "ownship: 0.0000, 0.0000  hd=0.0° ..."
        // Strategy: parse out lat/lon/hd/sp/alt regardless; only mark
        // valid=true when lat != 0 OR lon != 0. The reset block in
        // onPause always pushes exactly (0, 0, …), so this is the
        // natural "do we have a real position" signal.
        try {
            // Strip the "ownship:" prefix + leading whitespace so the
            // coords end up in parts[0] like parseOwnshipState() does.
            int start = ownStr.indexOf(':');
            if (start >= 0) {
                start++;
                while (start < ownStr.length() && ownStr.charAt(start) <= ' ') start++;
                final String body = ownStr.substring(start);
                final String[] parts = body.split("\\s+");
                if (parts.length >= 4) {
                    final String coords = parts[0];
                    final int comma = coords.indexOf(',');
                    if (comma > 0) {
                        final float lat = (float) Double.parseDouble(
                            coords.substring(0, comma).trim());
                        final float lon = (float) Double.parseDouble(
                            parts[1].trim());
                        final float hd  = (float) parseTaggedFloatish(
                            parts.length > 2 ? parts[2] : null, "hd=", "°");
                        final float sp  = (float) parseTaggedFloatish(
                            parts.length > 3 ? parts[3] : null, "sp=", "m/s");
                        final float alt = (float) parseTaggedFloatish(
                            parts.length > 4 ? parts[4] : null, "alt=", "ft");

                        // Treat the freshly-reset shape as invalid so
                        // the next onResume doesn't push (0,0,…) into
                        // a brand-new engine.
                        final boolean valid = (lat != 0.0f || lon != 0.0f);
                        ed.putBoolean(K_OWN_VALID, valid);
                        ed.putFloat(K_OWN_LAT, lat);
                        ed.putFloat(K_OWN_LON, lon);
                        ed.putFloat(K_OWN_HDG, hd);
                        ed.putFloat(K_OWN_SPD, sp);
                        ed.putFloat(K_OWN_ALT, alt);
                        android.util.Log.i("OpenFlightP",
                            "persist: ownship saved valid=" + valid +
                            " lat=" + lat + " lon=" + lon +
                            " hd="  + hd  + " sp=" + sp  + " alt=" + alt);
                    }
                }
            }
        } catch (RuntimeException ignored) {
            // Malformed ownship string — same policy as camera: leave
            // the previous valid pose in place.
        }

        // Mode toggles were already mirrored by their click handlers;
        // this is the belt-and-braces save in case the user toggled
        // then immediately HOME'd before the click handler finished.
        ed.putInt(K_FOLLOW_MODE, followMode);
        ed.putInt(K_ORIENT_MODE, orientationMode);

        // apply() is async (queued to the prefs thread); for our
        // goal of "the next onResume sees these values", that's
        // fast enough — apply() flushes to disk before the
        // process is actually killed under low-memory pressure,
        // and on a normal HOME/resume the activity is just paused,
        // not destroyed, so the in-memory prefs cache survives
        // regardless.
        ed.apply();
    }

    /**
     * Parse {@code "<tag>VALUE"} from {@code src} where VALUE is the
     * longest run of characters following the tag that is neither
     * whitespace, '+', '-', '.', nor a digit. Returns NaN if the tag
     * is missing or the value isn't a valid float.
     *
     * <p>Used for the camera's {@code "lat=%.4f lon=%.4f zoom=%.2f
     * vw=%u vh=%u"} string.
     */
    private static float parseTaggedFloat(String src, String tag) {
        final int t = src.indexOf(tag);
        if (t < 0) return Float.NaN;
        int v = t + tag.length();
        int end = v;
        while (end < src.length()) {
            final char c = src.charAt(end);
            if (c == ' ' || c == '\t' || c == '\n') break;
            end++;
        }
        try {
            return Float.parseFloat(src.substring(v, end).trim());
        } catch (NumberFormatException ex) {
            return Float.NaN;
        }
    }

    /**
     * Parse {@code "<tag>VALUE<suffix>"} from {@code part} where
     * VALUE runs from after the tag until the first non-numeric
     * non-sign character (the suffix is a unit like "°", "m/s",
     * "ft"). Returns NaN if part is null / has no tag / no digits.
     *
     * <p>Used for the ownship's {@code "hd=120.0°"}, {@code "sp=22.5m/s"},
     * {@code "alt=4500.0ft"} fields — each lives in its own split part,
     * so we don't scan the whole string for the tag.
     */
    private static float parseTaggedFloatish(String part, String tag, String suffix) {
        if (part == null) return Float.NaN;
        final int t = part.indexOf(tag);
        if (t < 0) return Float.NaN;
        int v = t + tag.length();
        int end = v;
        while (end < part.length()) {
            final char c = part.charAt(end);
            if ((c < '0' || c > '9') && c != '.' && c != '-' && c != '+') break;
            end++;
        }
        try {
            return Float.parseFloat(part.substring(v, end).trim());
        } catch (NumberFormatException ex) {
            return Float.NaN;
        }
    }

    // -------------------------------------------------------------------
    // Top-right round menu
    // -------------------------------------------------------------------

    /**
     * Pop the dropdown menu anchored to the round button the user
     * just tapped. Items are defined in {@code res/menu/main_menu.xml};
     * the current commit only logs the choice — each item gets its
     * own screen in a follow-up.
     */
    private void showMainMenu(View anchor) {
        final PopupMenu popup = new PopupMenu(this, anchor);
        popup.getMenuInflater().inflate(R.menu.main_menu, popup.getMenu());
        popup.setOnMenuItemClickListener(item -> {
            final int id = item.getItemId();
            // ponytail: items log only; the real screens ship later.
            if (id == R.id.menu_flight_plan) {
                showFlightPlanList();
            } else if (id == R.id.menu_alerts) {
                showAlertsPanel();
            } else if (id == R.id.menu_filter) {
                showFilterPanel();
            } else if (id == R.id.menu_downloads) {
                showDownloadList();
            } else if (id == R.id.menu_key) {
                showKeyPanel();
            } else if (id == R.id.menu_map_data) {
                showMapDataPanel();
            }
            return true;
        });
        popup.show();
    }

    /**
     * Open the Key / legend side-drawer. Lazily constructs the
     * panel; subsequent calls toggle or re-show depending on state.
     */
    private void showKeyPanel() {
        if (keyPanel == null) {
            keyPanel = new KeySidePanel(this, (android.widget.FrameLayout) binding.getRoot());
        }
        if (keyPanel.isShowing()) {
            keyPanel.hide();
        } else {
            keyPanel.show();
        }
    }

    /**
     * Open the Map Data / About side-drawer. Toggles if already
     * showing. The panel shows the per-source attribution required
     * by the upstream data licences; per-source snapshot / packaging
     * dates are read from {@link #nativeDataSources()} on each show.
     */
    private void showMapDataPanel() {
        if (mapDataPanel == null) {
            mapDataPanel = new com.openflightp.ui.MapDataSidePanel(
                this, (android.widget.FrameLayout) binding.getRoot());
        }
        if (mapDataPanel.isShowing()) {
            mapDataPanel.hide();
        } else {
            mapDataPanel.show();
        }
    }

    /**
     * Open the Filter side-drawer. Toggles if already showing. See
     * {@link FilterSidePanel} for the per-row bit definitions and
     * the JNI surface in {@code native-lib.cpp} for the engine side.
     */
    private void showFilterPanel() {
        if (filterPanel == null) {
            filterPanel = new FilterSidePanel(this, (android.widget.FrameLayout) binding.getRoot());
        }
        if (filterPanel.isShowing()) {
            filterPanel.hide();
        } else {
            filterPanel.show();
        }
    }

    /**
     * Open the Download list side-drawer. Lazily creates the
     * {@link DownloadStore} on first access (the on-disk JSON is
     * read in the ctor) and the panel. Subsequent calls toggle.
     * Mirrors {@link #showFlightPlanList()} — the two side-drawers
     * are siblings, so the wiring pattern is the same.
     */
    private void showDownloadList() {
        ensureDownloadStore();
        if (downloadListPanel == null) {
            downloadListPanel = new DownloadListPanel(
                    this, (android.widget.FrameLayout) binding.getRoot(),
                    this::startNewDownloadSelection);
        }
        if (downloadListPanel.isShowing()) {
            downloadListPanel.hide();
        } else {
            downloadListPanel.show();
        }
    }

    /**
     * Enter bbox drag mode for a new download. Called from
     * {@link DownloadListPanel}'s "+ New" button. The list is
     * already hidden by the panel before this fires, so the user
     * sees the map go straight into the drag-cursor / dashed
     * overlay state. The drag is consumed by
     * {@link #onMapTouch} which, on ACTION_UP, saves the result
     * into {@link DownloadStore} and shows the green persistent
     * highlight.
     */
    public void startNewDownloadSelection() {
        bboxSelectionActive = true;
        if (binding != null) {
            binding.boundingBoxOverlay.setActive(true);
            binding.boundingBoxOverlay.clearSelection();
        }
    }

    private void ensureDownloadStore() {
        if (downloadStore == null) {
            downloadStore = new com.openflightp.ui.DownloadStore(this);
        }
    }

    // -------------------------------------------------------------------
    // Step 8 — alerts side-drawer + cone overlay + stack view
    // -------------------------------------------------------------------

    /**
     * Lazy initializer for the alerts panel + store. Called
     * from {@link #showAlertsPanel()} so we don't pay for the
     * store before the user has ever opened the menu.
     */
    public AlertStore alertStore() {
        if (alertStore == null) {
            alertStore = new AlertStore(this);
        }
        return alertStore;
    }

    /**
     * Most recent ownship pose (set on every overlay tick).
     * Used by the dismiss handler in {@link AlertStackView} so
     * the anti-flap merge has a current lat/lon + timestamp.
     */
    public AlertStackView.OwnshipStateLite lastOwnshipPose() {
        return lastOwnshipPose;
    }

    /**
     * Single tick of the alert pipeline. Reads ownship pose,
     * runs the evaluator, merges with anti-flap, repaints
     * the stack view, and (if visible) the cone overlay.
     */
    public void tickAlerts() {
        if (alertStore == null) return;
        final String stateStr = nativeOwnshipState();
        final AlertStackView.OwnshipStateLite pose = parseOwnshipState(stateStr);
        if (pose == null) return;
        lastOwnshipPose = pose;
        final AlertEvaluator evaluator = new AlertEvaluator();
        final java.util.List<Alert> candidates =
            evaluator.evaluate(
                new AlertEvaluator.OwnshipPose(
                    pose.lat, pose.lon, pose.altitudeMSLFt,
                    pose.headingDeg, true),
                alertStore.thresholds(),
                MAIN_ACTIVITY_PROBE_INSTANCE,
                System.currentTimeMillis());
        alertStore.replaceAll(candidates, pose.lat, pose.lon,
                              System.currentTimeMillis());
        if (alertStackView != null) {
            alertStackView.setAlerts(alertStore.alerts());
            // activity_main.xml declares the stack visibility="gone"
            // so an empty cone is invisible at first launch; the
            // first tickAlerts() that fires (now always — the
            // alertStore is eagerly created in onCreate) flips it
            // visible.
            alertStackView.setVisibility(View.VISIBLE);
        }
        if (coneOverlayView != null) {
            if (alertStore.isConeVisible()) {
                coneOverlayView.setConeFromOwnship(
                    new AlertEvaluator.OwnshipPose(
                        pose.lat, pose.lon, pose.altitudeMSLFt,
                        pose.headingDeg, true));
                // Same story as the stack above: gone-by-default in the
                // XML, first tickAlerts() makes it visible. setVisibility
                // is a no-op when the view is already visible, so this
                // is safe on every subsequent tick.
                coneOverlayView.setVisibility(View.VISIBLE);
            } else {
                // Toggle off: hide the view AND drop the cached
                // ownship pose so re-enabling shows the cone at
                // the live ownship position. Without clearCone()
                // the view would reappear at the last-known
                // lat/lon (screen-locked to that stale point)
                // until the next setConeFromOwnship() call
                // updates it.
                coneOverlayView.clearCone();
                coneOverlayView.setVisibility(View.GONE);
            }
        }
    }

    /**
     * A standard {@link AlertEvaluator.MainActivityProbe} that
     * delegates to the static natives on MainActivity. Created
     * once on class load; the evaluator instances are
     * short-lived but the probe is reused.
     */
    private static final AlertEvaluator.MainActivityProbe
            MAIN_ACTIVITY_PROBE_INSTANCE = new AlertEvaluator.MainActivityProbe() {
        @Override public int nativeGetObstaclesInCone(
                double minLat, double minLon,
                double maxLat, double maxLon,
                int[] idsOut, double[] latOut, double[] lonOut,
                double[] heightMSLOut) {
            return MainActivity.nativeGetObstaclesInCone(
                minLat, minLon, maxLat, maxLon,
                idsOut, latOut, lonOut, heightMSLOut);
        }
    };

    /**
     * Show the alerts side-drawer. Idempotent (does nothing
     * if already showing).
     */
    public void showAlertsPanel() {
        if (alertsPanel == null) {
            alertsPanel = new AlertsSidePanel(this, rootContainer);
        }
        alertsPanel.show();
    }

    /**
     * Parse the {@code nativeOwnshipState()} format string
     * into a {@link AlertStackView.OwnshipStateLite}.
     * Returns null if the format doesn't match the expected
     * shape (GPS not yet available). Format:
     * {@code "ownship: LL.LLLL, LLL.LLLL  hd=DDD.D°  sp=DDDD.Dm/s  alt=AAAAAAA.Aft"}.
     *
     * <p>The C++ format emits a SPACE after the leading colon
     * (so parts[0] is just {@code "ownship:"} and the lat/lon
     * are split across parts[1]/parts[2] on a whitespace
     * split). Strip the "ownship:" prefix including the
     * optional trailing whitespace, then the original
     * whitespace-split logic applies. Speed and altitude
     * are both parsed: speed is currently discarded (the
     * cone overlay only needs heading, and the stack view's
     * {@code bearingDeg} is the obstacle's bearing offset
     * from the ownship heading, not the ground speed) but
     * altitude is required — without it the alerts
     * classifier treats every in-cone obstacle as
     * ground-level and fires RED for everything.
     */
    private AlertStackView.OwnshipStateLite parseOwnshipState(String s) {
        if (s == null) return null;
        try {
            // Strip "ownship:" + any whitespace so the coords
            // end up in parts[0] like the original split-on-"\s+"
            // parser assumed. The C++ format is "ownship: %.4f,..."
            // (space after colon), so we must consume that space
            // or the lat gets a leading whitespace that throws
            // the parse off-by-one.
            int start = s.indexOf(':');
            if (start < 0) return null;
            start++;
            while (start < s.length() && s.charAt(start) <= ' ') start++;
            final String body = s.substring(start);
            final String[] parts = body.split("\\s+");
            // parts[0] = "lat,"   (trailing comma; the lon is in
            //                      parts[1] because the C++ format
            //                      has a SPACE between "lat," and
            //                      "lon" — i.e. "%.4f, %.4f")
            // parts[1] = "lon"
            // parts[2] = "hd=DDD.D°"
            // parts[3] = "sp=DDDD.Dm/s"
            // parts[4] = "alt=AAAAAAA.Aft"
            if (parts.length < 4) return null;
            final String coords = parts[0];
            final int comma = coords.indexOf(',');
            if (comma < 0) return null;
            final double lat = Double.parseDouble(coords.substring(0, comma).trim());
            final double lon = Double.parseDouble(parts[1].trim());
            final String hdStr = parts[2];
            final int eq = hdStr.indexOf('=');
            if (eq < 0) return null;
            final int degIdx = hdStr.indexOf('°');
            if (degIdx < 0) return null;
            final double heading = Double.parseDouble(
                hdStr.substring(eq + 1, degIdx).trim());
            // Altitude: optional 5th part. Default to 0.0 if
            // missing (older format). Treated as "on the
            // ground" by the classifier — see the conservative
            // failure-mode comment in LocationProvider.
            double altitudeMSLFt = 0.0;
            if (parts.length >= 5) {
                final String altStr = parts[4];
                final int altEq = altStr.indexOf('=');
                if (altEq >= 0) {
                    altitudeMSLFt = Double.parseDouble(
                        altStr.substring(altEq + 1).replace("ft", "").trim());
                }
            }
            return new AlertStackView.OwnshipStateLite(
                lat, lon, altitudeMSLFt, heading, System.currentTimeMillis());
        } catch (RuntimeException e) {
            return null;
        }
    }

    // -------------------------------------------------------------------
    // End Step 8
    // -------------------------------------------------------------------

    /** Accessor for the download store. Lazily inits. */
    public com.openflightp.ui.DownloadStore downloadStore() {
        ensureDownloadStore();
        return downloadStore;
    }

    /** Accessor for the download list panel. May be null until shown. */
    public com.openflightp.ui.DownloadListPanel downloadListPanel() {
        return downloadListPanel;
    }

    /**
     * Called whenever the download store's active id changes
     * (via a row tap, a delete of the active entry, or a newly-
     * created entry). Pushes the new active bbox to the overlay
     * so the green highlight appears / disappears. Also refreshes
     * the list panel's stripe state.
     */
    public void onActiveDownloadChanged() {
        updatePersistentBbox();
        if (downloadListPanel != null) {
            downloadListPanel.refresh();
        }
    }

    /**
     * Read the current active download from the store and push
     * its bbox to the overlay. No-op if there is no store, no
     * active download, or the overlay is missing (pre-bind).
     */
    private void updatePersistentBbox() {
        if (binding == null) return;
        if (downloadStore == null) return;
        final DownloadStore.Download active = downloadStore.activeDownload();
        if (active == null) {
            binding.boundingBoxOverlay.clearPersistentBbox();
            return;
        }
        binding.boundingBoxOverlay.setPersistentBbox(
                active.minLat, active.minLon,
                active.maxLat, active.maxLon);
    }

    /**
     * Called from {@link com.openflightp.ui.MapRenderer#onDrawFrame}
     * once per frame. The overlay's persistent-bbox screen rect
     * depends on the camera, so we re-project it every frame; the
     * overlay's onDraw is cheap when the rect hasn't changed.
     *
     * <p>Guarded by a no-op fast path: when there's no active
     * download (the common case) we skip the recompute entirely.
     */
    public static void onRenderFrameCameraTick() {
        final MainActivity me = sInstance;
        if (me == null || me.binding == null) return;
        if (me.downloadStore == null) return;
        if (me.downloadStore.activeDownload() == null) return;
        me.binding.boundingBoxOverlay.recomputePersistRect();
        me.binding.boundingBoxOverlay.invalidate();
        // Step 8 — re-project the cone's 3 lat/lon corners on every
        // camera change so the triangle tracks pan/zoom/rotation.
        // Cheap when no cone is set (early-out in recompute()).
        if (me.coneOverlayView != null) me.coneOverlayView.recompute();
    }

    /**
     * Open the Flight Plan list side-drawer. Lazily creates the
     * {@link FlightPlanStore} on first access (the on-disk JSON is
     * read in the ctor) and the panel. Subsequent calls toggle.
     */
    private void showFlightPlanList() {
        ensureFlightPlanStore();
        if (flightPlanListPanel == null) {
            flightPlanListPanel = new FlightPlanListPanel(
                this, (android.widget.FrameLayout) binding.getRoot(),
                this::showFlightPlanEditorForNew);
        }
        if (flightPlanListPanel.isShowing()) {
            flightPlanListPanel.hide();
        } else {
            flightPlanListPanel.show();
        }
    }

    private void ensureFlightPlanStore() {
        if (flightPlanStore == null) {
            flightPlanStore = new com.openflightp.ui.FlightPlanStore(this);
            // Push the saved state to the engine so the line + markers
            // are visible immediately on cold start (or any time the
            // store is re-created, e.g. after onDestroy).
            flightPlanStore.pushActiveToNative(this);
        }
    }

    /** Accessor for child panels. Lazily inits. */
    public com.openflightp.ui.FlightPlanStore flightPlanStore() {
        ensureFlightPlanStore();
        return flightPlanStore;
    }

    /** Map view accessor — used by the flight plan editor to set
     *  pick mode and to dim the map while editing. */
    public com.openflightp.ui.MapGLSurfaceView mapView() {
        return binding != null ? binding.mapGl : null;
    }

    /** List panel accessor — used by the editor to refresh the
     *  list on save / close. */
    public com.openflightp.ui.FlightPlanListPanel flightPlanListPanel() {
        return flightPlanListPanel;
    }

    /** Open the editor for a new (empty) plan. */
    public void showFlightPlanEditorForNew() {
        showFlightPlanEditor(0);
    }

    /**
     * Open the editor for `existingId` (0 = new). The editor inflates
     * a full-screen page over the activity; closing it returns to
     * the list panel.
     */
    public void showFlightPlanEditor(int existingId) {
        ensureFlightPlanStore();
        if (flightPlanEditorPanel == null) {
            flightPlanEditorPanel = new FlightPlanEditorPanel(
                this, (android.widget.FrameLayout) binding.getRoot());
        }
        flightPlanEditorPanel.open(existingId);
    }

    // -------------------------------------------------------------------
    // JNI native method declarations
    // -------------------------------------------------------------------

    public static native String nativeHandshake();
    public static native boolean nativeSetHttpClient(HttpClient client);
    public static native boolean nativeOpenOfflineStore(String path);
    public static native boolean nativeOpenSessionCache(String path);
    public static native void nativeSetTileBackends();
    public static native byte[] nativeFetchTile(int z, int x, int y);
    public static native long nativeGetCacheSize();
    public static native int nativeLoadOpenAir(String path);
    public static native int nativeCountAirspaces();
    public static native int nativeLoadObstacles(String path);
    public static native int nativeCountObstacles();
    public static native int[] nativeQueryObstacles(double lat, double lon, double radiusKm);
    public static native float[] nativeTriangulateAirspace(int index);
    public static native int nativeDownloadRegion(
        double minLat, double minLon,
        double maxLat, double maxLon,
        int zMin, int zMax,
        String outputPath);
    public static native boolean nativeInitGl(int width, int height, Surface surface);
    public static native void nativeResizeGl(int width, int height,
                                            Surface surface);
    public static native void nativeShutdownGl();
    public static native String nativeFrameStats();
    public static native boolean nativeOpenTilesDatabase(String path);
    public static native void nativeCloseTilesDatabase();
    public static native boolean nativeOpenAirspacesDatabase(AssetManager mgr, String path);
    public static native void nativeCloseAirspacesDatabase();
    public static native String nativeAirspacesState();

    /**
     * Map Data / About side-drawer provenance summary. Each line is
     * {@code "key|text"}; the panel reads {@code airspaces} and
     * {@code obstacles} to populate the per-source attribution.
     * Returns "engine-not-ready" before initGl.
     */
    public static native String nativeDataSources();
    public static native boolean nativeOpenObstaclesDatabase(AssetManager assetManager, String path);
    public static native boolean nativeOpenObstaclesDatabaseAsync(AssetManager assetManager, String path);
    public static native void nativeCloseObstaclesDatabase();
    public static native String nativeObstaclesState();
    public static native void nativeSetCamera(double lat, double lon, double zoom);
    public static native void nativeEnqueueScroll(double dx, double dy);
    public static native void nativeEnqueueScale(double factor);
    public static native void nativeTick(double deltaMs);
    public static native void nativeDrawTiles();
    public static native String nativeCameraState();
    public static native void nativeSetOwnship(double lat, double lon,
                                               double headingDeg, double speedMps,
                                               boolean valid);
    /** Altitude-only writer. Called from
     *  {@link com.openflightp.ui.LocationProvider#onLocationChanged}
     *  with the metres → feet-converted altitude. Lives on its
     *  own native entry point so the existing 5-arg
     *  {@link #nativeSetOwnship} signature is preserved. */
    public static native void nativeSetOwnshipAltitude(double altitudeMSLFt);
    public static native void nativeSetFollowMode(int mode);
    public static native void nativeSetOrientationMode(int mode);
    public static native String nativeOwnshipState();
    public static native String nativeFollowMode();
    public static native String nativeOrientationMode();

    // -------------------------------------------------------------------
    // Filter surface — see Engine::setLayerEnabled / setObstacleTypeFilter
    //                  / setNavaidTypeFilter in core/Engine.hpp.
    // -------------------------------------------------------------------

    /**
     * Enable or disable one whole map layer.
     *
     * @param layerId 0=Airspace, 1=Obstacles, 2=Aerodromes, 3=Helistops,
     *                4=Navaids, 5=Ownship.
     */
    public static native void nativeSetLayerEnabled(int layerId, boolean enabled);

    /** Replace the whole master layer mask in one call. */
    public static native void nativeSetLayerMask(int mask);

    /**
     * Per-obstacle-type filter. Bit 0=Tower, 1=Monopole, 2=Wind,
     * 3=Mast, 4=Antenna, 5=Pole, 6=Chimney, 7=Building, 8=Pylon
     * (Power/Transmission), 9=Other. 1=visible, 0=hidden.
     */
    public static native void nativeSetObstacleTypeFilter(int mask);

    /**
     * Per-aerodrome-type filter. Bit 0=AD (aerodrome), 1=HP
     * (helistop). 1=visible, 0=hidden. Master layer bits still
     * gate the draw call (see Engine::tick); the per-type mask
     * filters individual records inside the draw.
     */
    public static native void nativeSetAerodromeTypeFilter(int mask);

    /**
     * Per-navaid-type filter. Bit 0=VOR, 1=VOR-DME, 2=DME, 3=NDB,
     * 4=TACAN, 5=Other. 1=visible, 0=hidden.
     */
    public static native void nativeSetNavaidTypeFilter(int mask);

    // -------------------------------------------------------------------
    // Phase 2 — aerodrome / helistop overlay
    // -------------------------------------------------------------------

    /**
     * Open the aerodrome CSV from an APK asset, blocking the calling
     * thread. Uses AASSET_MODE_BUFFER (single-shot read). Mirrors the
     * {@code nativeOpenObstaclesDatabase} surface so a future file-
     * import flow can populate the engine from an arbitrary path.
     */
    public static native boolean nativeOpenAerodromesDatabase(
            AssetManager assetManager, String path);

    /**
     * Worker-thread variant: AASSET_MODE_STREAMING + chunked read. Use
     * for any path that might exceed a few hundred KB. The Java side
     * calls this from a {@code new Thread(...)} so the UI never blocks.
     */
    public static native boolean nativeOpenAerodromesDatabaseAsync(
            AssetManager assetManager, String path);

    public static native void nativeCloseAerodromesDatabase();

    /**
     * Phase 2 follow-up — load the pre-baked 256x256 RGBA8 SDF atlas
     * (262144 bytes) that the AerodromeRenderer's label path samples
     * to draw crisp, antialiased ICAO labels. Called from a worker
     * thread (sdf-atlas-loader); the engine caches the bytes and the
     * GL thread's next frame uploads them. {@code path} is the
     * "/assets/sdf_atlas.bin" prefix form (the leading "/assets/" is
     * stripped before the AAssetManager_open call). Returns false if
     * the asset is missing or not exactly 262144 bytes.
     */
    public static native boolean nativeOpenSdfAtlas(
            AssetManager assetManager, String path);

    /** Releases the GL texture. Safe to call when the atlas was never loaded. */
    public static native void nativeCloseSdfAtlas();

    /**
     * Loads the ownship icon PNG (airplane silhouette, transparent
     * background) from the bundled assets and hands the bytes to the
     * engine. Called from a worker thread (ownship-icon-loader); the
     * engine caches the bytes and the GL thread's next frame decodes
     * the PNG + uploads the texture lazily. {@code path} is the
     * "/assets/ownship_icon.png" prefix form (the leading "/assets/"
     * is stripped before the AAssetManager_open call). Returns false
     * if the asset is missing or out of the supported size range.
     */
    public static native boolean nativeSetOwnshipIcon(
            AssetManager assetManager, String path);

    /** Releases the ownship icon texture. Safe to call when the icon was never loaded. */
    public static native void nativeCloseOwnshipIcon();

    /** "aerodromes: N visible / M total" or "engine-not-ready". */
    public static native String nativeAerodromesState();

    /**
     * Tap handler. Returns a pipe-delimited String
     * {@code "ICAO|NAME|LAT|LON|TYPE|ELEVFT"} on hit, or {@code null}
     * on miss / engine-not-ready.
     */
    public static native String nativeOnMapTap(double sx, double sy);

    // -------------------------------------------------------------------
    // Phase E — navaids (VOR / DME / NDB) JNI surface
    // -------------------------------------------------------------------

    /**
     * Async loader for the ZA-navaids.csv asset. Mirrors
     * {@link #nativeOpenAerodromesDatabaseAsync}: AAssetManager
     * STREAMING + chunked read on the worker thread, then
     * {@code g_engine.openNavaidsDatabaseFromText} which caches the
     * bytes if the GL context is not yet up and the GL thread's
     * tick() drains them on the next frame.
     */
    public static native boolean nativeOpenNavaidsDatabaseAsync(
        android.content.res.AssetManager assets, String path);

    /** Releases the navaid store. Safe to call when the database was never opened. */
    public static native void nativeCloseNavaidsDatabase();

    /** "navaids: N visible / M total" or "engine-not-ready". */
    public static native String nativeNavaidsState();

    /**
     * Tap handler. Returns a pipe-delimited String
     * {@code "IDENT|NAME|FREQ_KHZ|LAT|LON|TYPE"} on hit, or {@code null}
     * on miss / engine-not-ready. FREQ_KHZ is the integer kHz
     * (e.g. 115200 for JSV at 115.2 MHz; 345 for ER NDB) so the Java
     * side can format it as "115.20 MHz" or "345 kHz" based on type.
     */
    public static native String nativeOnNavaidTap(double sx, double sy);

    // -------------------------------------------------------------------
    // Step 13 — bounding-box selection surface
    // -------------------------------------------------------------------

    /**
     * Step 13: convert a viewport pixel (sx, sy) to geographic
     * (lat, lon) using the current camera projection.
     * Returns a 2-element double array {lat, lon}.
     */
    public static native double[] nativeScreenToLatLon(double sx, double sy);

    /**
     * Forward projection: lat/lon -> viewport pixel (sx, sy). Mirrors
     * nativeScreenToLatLon. Used by BoundingBoxOverlayView to
     * position the green persistent download-highlight bbox as the
     * camera pans / zooms. Returns null on engine-not-ready.
     */
    public static native double[] nativeLatLonToScreen(double lat, double lon);

    /**
     * Cone-only isotropic forward projection: lat/lon -> viewport
     * pixel (sx, sy). Same result type as {@link
     * #nativeLatLonToScreen} but rotates the slippy delta BEFORE
     * applying per-axis aspect correction, so the cone triangle
     * stays isoceles regardless of viewport aspect ratio. Used
     * exclusively by {@code ConeOverlayView}'s projector; returns
     * null on engine-not-ready.
     */
    public static native double[] nativeLatLonToScreenIsotropic(double lat, double lon);

    /**
     * Quadtree query for the alerts feature. Fills the four
     * parallel int/double arrays with the obstacles whose AABB
     * intersects the cone footprint. Caller pre-allocates arrays
     * of length ≥ 512; returns the count actually filled. Returns
     * -2 if the caller didn't pre-allocate; -1 if engine not ready.
     * Type is NOT returned — the Java side resolves it from the
     * obstacle id via the same type-bit table the Filter panel uses.
     */
    public static native int nativeGetObstaclesInCone(
            double minLat, double minLon,
            double maxLat, double maxLon,
            int[]    idsOut,
            double[] latOut, double[] lonOut,
            double[] heightMSLOut);

    // -------------------------------------------------------------------
    // Flight plan surface
    // -------------------------------------------------------------------
    //
    // The Java FlightPlanStore owns the on-disk JSON and pushes the
    // whole plan list (and the active id) to the engine whenever it
    // changes. The engine only stores the active plan for drawing;
    // the inactive plans are kept in the Java store and never sent
    // to GL.
    //
    // nativeSetFlightPlans:
    //   names    — String[]   one per plan, the user-facing name
    //   ids      — int[]      1-based, matches the position in the store
    //   ptCounts — int[]      number of (lat, lon) pairs per plan
    //   pts      — double[]   flat concatenation of all lat/lon pairs
    //                         (lat0, lon0, lat1, lon1, …) for plan 0,
    //                         then plan 1, etc. Length must equal
    //                         2 × Σ ptCounts.
    // nativeSetActiveFlightPlan:
    //   id — 0 to clear, otherwise an id that was in the last
    //        nativeSetFlightPlans call.
    public static native void nativeSetFlightPlans(String[] names,
                                                   int[] ids,
                                                   int[] ptCounts,
                                                   double[] pts);
    public static native void nativeSetActiveFlightPlan(int id);
}
