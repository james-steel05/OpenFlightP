package com.openflightp.ui;

import android.opengl.GLSurfaceView;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/**
 * GLSurfaceView.Renderer that drives the native engine's render loop.
 *
 * <p>This class is the GL-thread bridge into the C++ engine:
 * <ul>
 *   <li>{@code onSurfaceCreated} — acquires the {@link Surface} from
 *       the {@link MapGLSurfaceView}'s {@code SurfaceHolder} and
 *       triggers {@code MainActivity.nativeInitGl}. The current JNI
 *       symbol accepts a raw {@code long} (the existing Step 7
 *       implementation casts it to {@code ANativeWindow*}); the
 *       Surface is acquired for use by the Step 8 Task 8 rewrite
 *       which will switch the JNI signature to take a jobject and
 *       call {@code ANativeWindow_fromSurface}. (Width/height may be
 *       0 on first call; the engine re-applies the viewport when
 *       {@code onSurfaceChanged} fires.)</li>
 *   <li>{@code onSurfaceChanged} — calls
 *       {@code MainActivity.nativeResizeGl(width, height)} so the engine
 *       can update its GL viewport.</li>
 *   <li>{@code onDrawFrame} — ticks the engine
 *       ({@code MainActivity.nativeTick(16.67)}). {@code tick()} already
 *       draws both the visible-tile map and the airspace overlay, so no
 *       separate {@code nativeDrawTiles} call is needed here.</li>
 * </ul>
 *
 * <p>The two native methods called here exist at Java compile time
 * (the symbols are resolved at runtime via JNI). {@code Tick} is added
 * in Task 8.
 */
public class MapRenderer implements GLSurfaceView.Renderer {

    /**
     * Frame budget for {@code nativeTick}. 16.67 ms ≈ 60 Hz. The value
     * is a hint to the engine's adaptive-load code; the actual frame
     * pacing is driven by the {@link GLSurfaceView} render thread.
     */
    private static final double FRAME_BUDGET_MS = 16.67;

    private final MapGLSurfaceView view;

    public MapRenderer(MapGLSurfaceView view) {
        this.view = view;
    }

    @Override
    public void onSurfaceCreated(GL10 unused, EGLConfig config) {
        // Step 8 / Task 8 — nativeInitGl now accepts a Java Surface
        // jobject; the C++ side resolves it to an ANativeWindow* via
        // ANativeWindow_fromSurface. The Surface is owned by the
        // MapGLSurfaceView's SurfaceHolder; we just hand the existing
        // reference to the native side. Width/height may be 0 on the
        // first call — the engine tolerates that and the viewport is
        // re-applied in onSurfaceChanged below.
        final android.view.Surface surface =
                (view != null && view.getHolder() != null)
                    ? view.getHolder().getSurface() : null;
        com.openflightp.MainActivity.nativeInitGl(0, 0, surface);
    }

    @Override
    public void onSurfaceChanged(GL10 unused, int width, int height) {
        com.openflightp.MainActivity.nativeResizeGl(width, height);
    }

    @Override
    public void onDrawFrame(GL10 unused) {
        // nativeTick() drains the input queue and draws both the
        // visible-tile map and the airspace overlay. Calling
        // nativeDrawTiles() here as well would re-draw the tile layer
        // on top of the airspaces, hiding the overlay.
        com.openflightp.MainActivity.nativeTick(FRAME_BUDGET_MS);
    }
}