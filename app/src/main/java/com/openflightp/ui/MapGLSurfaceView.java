package com.openflightp.ui;

import android.content.Context;
import android.opengl.GLSurfaceView;
import android.util.AttributeSet;
import android.view.GestureDetector;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;

import java.util.concurrent.CountDownLatch;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/**
 * GLSurfaceView subclass that owns the OpenFlightP tile-render surface
 * and translates touch gestures into native engine input events.
 *
 * <p>Touch events flow into a {@link GestureDetector} (for pan/scroll)
 * and a {@link ScaleGestureDetector} (for pinch-zoom). Each gesture
 * callback enqueues a corresponding input event into the native
 * engine:
 *
 * <ul>
 *   <li>{@code onScroll} -> {@code MainActivity.nativeEnqueueScroll(dx, dy)}</li>
 *   <li>{@code onScale}  -> {@code MainActivity.nativeSetCamera(lat, lon, targetZoom)}
 *       where {@code targetZoom} is the live cumulative zoom factor
 *       since the gesture began (see the {@code onScaleBegin} /
 *       {@code onScale} overrides below).</li>
 * </ul>
 *
 * <p>When an {@code OnTouchListener} is registered via
 * {@link #setOnTouchListener(View.OnTouchListener)}, the listener gets
 * first access to every touch event. If the listener returns {@code true}
 * the event is considered consumed and the gesture detectors are bypassed.
 * This lets callers (e.g. the bounding-box selection overlay) fully own
 * the touch stream while active.
 *
 * <p>The native side converts screen-pixel distances to lat/lon deltas
 * using the camera's pixel-to-degree ratio ({@code 360.0 / (256 * 2^zoom)})
 * and clamps the zoom factor to {@code [kMinZoom, kMaxZoom]}.
 *
 * <h3>Pinch-zoom lag fix</h3>
 *
 * <p>The previous handler forwarded {@link
 * android.view.ScaleGestureDetector#getScaleFactor()} directly to the
 * engine. That returns the per-MotionEvent ratio
 * {@code currentSpan / previousSpan}, which has two Android-level
 * issues for our use case:
 * <ol>
 *   <li>It is filtered by a ~128 ms touch-history smoothing window
 *       inside the framework; for a slow pinch the filtered
 *       per-frame ratio rounds to effectively {@code 1.0} for the
 *       entire gesture.</li>
 *   <li>{@code onScale} does not fire at all until the pinch has
 *       moved more than {@code mSpanSlop} from the initial span
 *       (the framework's "is this a real pinch?" debounce).</li>
 * </ol>
 * Combined, the visible effect was: no zoom during the gesture, then
 * a sudden zoom change 1-2 s after the user lifted their fingers
 * (when the smoothing window released the accumulated deltas).
 *
 * <p>The fix is to track the gesture-start span in {@code onScaleBegin}
 * and compute the <em>cumulative</em> zoom factor
 * {@code currentSpan / startSpan} in {@code onScale}. The camera zoom
 * is then <em>set</em> to {@code startZoom * cumulative} via
 * {@code nativeSetCamera}, not multiplied (which would double-count
 * the per-event ratio across callbacks). The cumulative factor has no
 * smoothing window, so slow pinches track the fingers in real time.
 *
 * <p>Because the camera is set (not multiplied) on every callback, the
 * Java side preserves the camera lat/lon captured at gesture start.
 * If the user is also panning during the pinch (the {@code
 * onScroll} path runs in parallel and updates the engine via
 * {@code nativeEnqueueScroll}), the cumulative zoom will be applied
 * around the pre-pan lat/lon for the duration of the gesture — the
 * standard "pinch-zoom around the centre" behaviour, which matches
 * what the user expects. The next gesture re-captures the live
 * lat/lon at {@code onScaleBegin}, so the panning across gestures
 * is preserved.
 */
public class MapGLSurfaceView extends GLSurfaceView {

    /** Detects scroll / fling / single-tap gestures. */
    private final GestureDetector gestureDetector;

    /** Detects pinch-zoom scale gestures. */
    private final ScaleGestureDetector scaleGestureDetector;

    /** Touch listener registered by the owner (e.g. MainActivity). */
    private View.OnTouchListener touchInterceptor;

    /**
     * Pick-mode flag. When true, the gesture listener routes
     * long-press events to {@link #pickListener} instead of
     * forwarding taps to the aerodrome / navaid card. The map
     * continues to pan and pinch as normal — only the tap path
     * is intercepted. Cleared by the editor once a point is
     * picked (or the user cancels).
     */
    private boolean pickMode = false;
    private PickListener pickListener = null;

    /** Long-press → lat/lon callback for the flight plan editor. */
    public interface PickListener {
        void onPicked(double lat, double lon);
    }

    /**
     * CountDownLatch that signals when nativeInitGl has completed on the GL
     * thread. MainActivity.onResume waits on this latch before calling any
     * JNI method that needs glState_ (e.g. openAirspacesDatabase).
     * The latch is counted down to 0 by onNativeInitGlReturned() inside
     * onSurfaceCreated on the GL thread, and reset to a fresh count of 1
     * by resetInitLatch() on the UI thread at the start of each onResume.
     * Without the reset, the second onResume (after a screen-lock /
     * surface-recreate cycle) would see a latch that's already at 0 and
     * proceed past the await before the new GL init had completed.
     */
    private CountDownLatch initCompletedLatch = new CountDownLatch(1);

    // -----------------------------------------------------------------
    // Pinch-zoom state (captured at onScaleBegin, consumed at onScale).
    //
    // The previous handler forwarded getScaleFactor() (per-MotionEvent
    // span ratio, smoothed by the framework) directly to the engine
    // which multiplied it per-frame. For a slow pinch the smoothed
    // per-frame factor is ~1.0 for the whole gesture — the visible
    // effect was no zoom during the gesture, then a sudden change
    // after the user lifted their fingers. The fix computes the
    // cumulative factor (currentSpan / startSpan) which has no
    // smoothing window and tracks the fingers in real time.
    // -----------------------------------------------------------------

    /** Camera zoom at the moment the pinch began. */
    private double gestureStartZoom = 0.0;

    /** Lat at the moment the pinch began (so the pinch zooms around centre). */
    private double gestureStartLat = 0.0;

    /** Lon at the moment the pinch began. */
    private double gestureStartLon = 0.0;

    /** Detector span (px between fingers) at the moment the pinch began. */
    private float gestureStartSpan = 0.0f;

    public MapGLSurfaceView(Context ctx) {
        this(ctx, null);
    }

    public MapGLSurfaceView(Context ctx, AttributeSet attrs) {
        super(ctx, attrs);

        // OpenGL ES 3.00 — matches the GLSL ES 3.00 shaders and the
        // libGLESv2 EGL config requested by RenderContext.
        setEGLContextClientVersion(3);

        // Render with the GL thread owning the EGL context; the
        // MapRenderer drives native init/draw on that thread.
        setRenderer(new MapRenderer(this));
        setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);

        gestureDetector = new GestureDetector(ctx, new GestureDetector.SimpleOnGestureListener() {
            @Override
            public boolean onDown(MotionEvent e) {
                return true;
            }

            @Override
            public boolean onScroll(MotionEvent e1, MotionEvent e2,
                                    float distanceX, float distanceY) {
                com.openflightp.MainActivity.nativeEnqueueScroll(
                        (double) distanceX, (double) distanceY);
                return true;
            }

            /**
             * Single-tap detection — fires on a confirmed tap (not on the
             * down event of a drag, scroll, or pinch). Forwards the raw
             * screen coordinates to MainActivity.onNavaidTap first
             * (Phase E — navaids take priority over aerodromes when
             * they overlap, e.g. JSV at FAOR), then to
             * MainActivity.onAerodromeTap. Each handler populates its
             * own CardView and hides the other on a miss; the order
             * just decides which one wins on a coincident hit.
             *
             * <p>Returning {@code true} consumes the event so the
             * framework does not also treat it as the first frame of a
             * scroll — otherwise the map would jitter on every tap.
             */
            @Override
            public boolean onSingleTapConfirmed(MotionEvent e) {
                // In pick mode, a single tap does nothing — the
                // user must long-press to drop a point. This
                // prevents accidental drops while moving the map
                // around to find the right spot.
                if (pickMode) return true;
                com.openflightp.MainActivity.onNavaidTap(e.getX(), e.getY());
                com.openflightp.MainActivity.onAerodromeTap(e.getX(), e.getY());
                return true;
            }

            /**
             * Long-press fires after ViewConfiguration.getLongPressTimeout()
             * (~500 ms by default) of finger-down with no significant
             * movement. The user spec asks for long-press to drop a
             * point when the editor is in pick mode. We forward
             * (x, y) to the pick listener, which converts to lat/lon
             * via the engine and writes it into the editor's plan.
             */
            @Override
            public void onLongPress(MotionEvent e) {
                if (!pickMode || pickListener == null) return;
                final double[] ll = com.openflightp.MainActivity
                        .nativeScreenToLatLon(e.getX(), e.getY());
                if (ll == null || ll.length < 2) return;
                pickListener.onPicked(ll[0], ll[1]);
            }
        });

        scaleGestureDetector = new ScaleGestureDetector(ctx, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
            @Override
            public boolean onScaleBegin(ScaleGestureDetector detector) {
                // Capture the gesture-start state once per pinch. The
                // live camera state is queried via the existing
                // nativeCameraState() string (cheap — this fires
                // once per gesture, not per MotionEvent) and the
                // start span is the framework's current pointer
                // separation. Both are stored on the outer class
                // and read by onScale below.
                gestureStartSpan = detector.getCurrentSpan();
                final double[] cam = parseCameraState(
                        com.openflightp.MainActivity.nativeCameraState());
                if (cam != null) {
                    gestureStartLat  = cam[0];
                    gestureStartLon  = cam[1];
                    gestureStartZoom = cam[2];
                } else {
                    // Engine not ready yet (e.g. pinch arrives in the
                    // first frame before GL is up). The nativeCameraState
                    // string would be "engine-not-ready". Fall back to
                    // the project default so onScale has something to
                    // work with once the engine catches up; the factor
                    // will still be applied correctly.
                    gestureStartLat  = -25.7333;
                    gestureStartLon  =  27.8833;
                    gestureStartZoom = 10.0;
                    gestureStartSpan = 1.0f; // prevent div-by-zero
                }
                return true; // tell the framework we want onScale callbacks
            }

            @Override
            public boolean onScale(ScaleGestureDetector detector) {
                if (gestureStartSpan > 0.0f) {
                    // Cumulative factor since gesture start — bypasses
                    // the framework's per-event smoothing window. The
                    // first onScale after onScaleBegin typically fires
                    // with currentSpan ~= startSpan + a small delta, so
                    // the cumulative factor is meaningfully != 1.0 even
                    // for a slow pinch.
                    final float currentSpan = detector.getCurrentSpan();
                    final float cumulative = currentSpan / gestureStartSpan;
                    final double targetZoom = gestureStartZoom * cumulative;
                    // The camera is *set* (not multiplied) on every
                    // callback; we re-assert the lat/lon captured at
                    // gesture start so the pinch zooms around the
                    // centre without drifting the pan. The scroll
                    // path (nativeEnqueueScroll) still updates lat/lon
                    // independently in parallel.
                    com.openflightp.MainActivity.nativeSetCamera(
                            gestureStartLat, gestureStartLon, targetZoom);
                }
                return true;
            }
        });
    }

    /**
     * Register a touch interceptor. While registered, every touch event is
     * first delivered to the interceptor. If the interceptor returns
     * {@code true} (consumed), the gesture detectors are bypassed and the
     * GL surface does not receive the event. Pass {@code null} to remove
     * the interceptor and restore normal gesture detection.
     */
    public void setTouchInterceptor(View.OnTouchListener l) {
        touchInterceptor = l;
    }

    /** Returns the latch that is counted down after nativeInitGl completes. */
    public CountDownLatch getInitCompletedLatch() {
        return initCompletedLatch;
    }

    /**
     * Called by MapRenderer after nativeInitGl returns to signal that the GL
     * context is ready and glState_ is valid. MUST be called on the GL thread.
     */
    public void onNativeInitGlReturned() {
        initCompletedLatch.countDown();
    }

    /**
     * Returns a fresh latch (count=1) and replaces the current one. The
     * replaced latch is left at whatever count it was; if it was already
     * counted down (a previous onSurfaceCreated completed), the awaiter
     * on the new latch will block until the NEXT onNativeInitGlReturned.
     * Synchronized so a concurrent onNativeInitGlReturned on the old
     * latch cannot race with the replacement.
     */
    public synchronized CountDownLatch resetInitLatch() {
        final CountDownLatch fresh = new CountDownLatch(1);
        initCompletedLatch = fresh;
        return fresh;
    }

    /**
     * Parse the {@code nativeCameraState()} status string into a
     * {@code double[3]} of {@code {lat, lon, zoom}}. Returns {@code null}
     * when the engine has not yet initialised (the string is
     * {@code "engine-not-ready"} or otherwise malformed).
     *
     * <p>Format produced by the C++ side
     * ({@code Java_..._nativeCameraState} in native-lib.cpp):
     * <pre>lat=%.4f lon=%.4f zoom=%.2f vw=%u vh=%u</pre>
     *
     * <p>Only the first three fields are needed; viewport width/height
     * are ignored. Parsing is done with a small index walk rather than
     * a regex to keep the per-gesture cost at the nanosecond level
     * (this is called once per pinch from {@code onScaleBegin}).
     */
    // Package-private so the JVM unit test in
    // src/test/java/com/openflightp/ui/MapGLSurfaceViewParserTest can
    // exercise the parse path without standing up the Android runtime.
    // The fields returned feed directly into the gesture-start
    // bookkeeping used by onScale.
    static double[] parseCameraState(String s) {
        if (s == null || s.isEmpty() || s.equals("engine-not-ready")) {
            return null;
        }
        try {
            final double lat  = parseTaggedDouble(s, "lat=");
            if (Double.isNaN(lat)) return null;
            final double lon  = parseTaggedDouble(s, "lon=");
            if (Double.isNaN(lon)) return null;
            final double zoom = parseTaggedDouble(s, "zoom=");
            if (Double.isNaN(zoom)) return null;
            return new double[] { lat, lon, zoom };
        } catch (NumberFormatException ex) {
            return null;
        }
    }

    /** Read the {@code key=...} field whose value precedes the next space. */
    private static double parseTaggedDouble(String s, String key) {
        final int start = s.indexOf(key);
        if (start < 0) return Double.NaN;
        int i = start + key.length();
        final int end = s.indexOf(' ', i);
        final String tok = (end < 0) ? s.substring(i) : s.substring(i, end);
        return Double.parseDouble(tok);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        if (touchInterceptor != null && touchInterceptor.onTouch(this, ev)) {
            return true;
        }
        scaleGestureDetector.onTouchEvent(ev);
        gestureDetector.onTouchEvent(ev);
        return true;
    }

    /**
     * Enter / leave point-pick mode. When {@code listener} is
     * non-null, long-press drops a point and reports it via the
     * callback. When null, normal tap-to-inspect behaviour resumes.
     * Pan + pinch keep working either way.
     */
    public void setPickMode(PickListener listener) {
        this.pickListener = listener;
        this.pickMode = (listener != null);
    }
}
