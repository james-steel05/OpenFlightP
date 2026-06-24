package com.openflightp;

import androidx.appcompat.app.AppCompatActivity;

import android.os.Bundle;
import android.widget.TextView;

import com.openflightp.databinding.ActivityMainBinding;

import java.io.File;

public class MainActivity extends AppCompatActivity {

    // Step 1 (M1) of build_plan.md: load the C++20 native engine. The
    // library name is defined in app/src/main/cpp/CMakeLists.txt as
    // `aviation_engine`.
    static {
        System.loadLibrary("aviation_engine");
    }

    private ActivityMainBinding binding;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        binding = ActivityMainBinding.inflate(getLayoutInflater());
        setContentView(binding.getRoot());

        // Display the C++ handshake string. This is the M1 verification
        // path: if the TextView populates, the CMake/NDK build, JNI
        // linkage, and System.loadLibrary call are all proven working.
        TextView tv = binding.sampleText;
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
        File regional = new File(getFilesDir(), "regional_smoke.mbtiles");
        int dl = nativeDownloadRegion(-26.5, 27.5, -26.0, 28.5, 5, 5,
                                      regional.getAbsolutePath());
        tv.append("  dl=" + dl);

        // M4 / Step 6 smoke probe — query an unloaded cache. Expected value
        // is NaN; the call exercises the JNI path end-to-end.
        double e = nativeQueryElevation(-26.1392, 28.2460);
        tv.append("  e=" + (Double.isNaN(e) ? "NaN" : String.valueOf(e)));

        // M5 / Step 7 smoke probe — try to init GL on the headless path
        // (no SurfaceHolder attached). Expected: nativeInitGl returns false,
        // nativeFrameStats returns "engine-not-ready". The NDK side exercises
        // the real EGL/GL path on a device.
        boolean glReady = nativeInitGl(640, 480, 0L);
        tv.append("  gl=" + (glReady ? "READY" : "off"));
        tv.append("  fs=" + nativeFrameStats());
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
     * Convention: lat is South-positive (matches OpenAir parser).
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
     * outside every loaded tile. Lat is South-positive.
     */
    public static native double nativeQueryElevation(double lat, double lon);

    /**
     * M5 / Step 7: initialise the EGL/GL ES 3.00 context with the supplied
     * {@code ANativeWindow*} (passed as a raw long). Returns true on
     * success. The Java side must wrap the SurfaceHolder's surface in a
     * native window pointer; for the headless smoke path, this method
     * returns false and the engine stays quiescent.
     */
    public static native boolean nativeInitGl(int width, int height,
                                              long nativeWindowPtr);

    /** M5 / Step 7: resize the GL viewport. No-op if init failed. */
    public static native void nativeResizeGl(int width, int height);

    /** M5 / Step 7: draw one test triangle and swap buffers. */
    public static native boolean nativeDrawTestTriangle();

    /** M5 / Step 7: tear down the EGL/GL ES context. */
    public static native void nativeShutdownGl();

    /**
     * M5 / Step 7: telemetry string of the form
     *   "frames=N totalMs=T lastMs=L lastDtMs=D allocCount=A"
     * or "engine-not-ready" if init failed.
     */
    public static native String nativeFrameStats();
}
