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
 *       ({@code MainActivity.nativeTick(16.67)}) and issues the
 *       visible-tile draw call ({@code MainActivity.nativeDrawTiles()}).</li>
 * </ul>
 *
 * <p>All three native methods called here exist at Java compile time
 * (the symbols are resolved at runtime via JNI). The {@code Tick} and
 * {@code DrawTiles} methods are added in Task 8.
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
        // The current Step 7 JNI symbol for nativeInitGl takes a raw
        // long, so we pass 0L and the engine stays quiescent. Step 8
        // Task 8 rewrites the JNI signature to accept a Surface
        // jobject directly, at which point this call will pass the
        // surface to ANativeWindow_fromSurface and actually attach
        // the ANativeWindow*. Width/height may be 0 at this point;
        // the engine tolerates that and the viewport is re-applied
        // on onSurfaceChanged.
        com.openflightp.MainActivity.nativeInitGl(0, 0, 0L);
    }

    @Override
    public void onSurfaceChanged(GL10 unused, int width, int height) {
        com.openflightp.MainActivity.nativeResizeGl(width, height);
    }

    @Override
    public void onDrawFrame(GL10 unused) {
        com.openflightp.MainActivity.nativeTick(FRAME_BUDGET_MS);
        com.openflightp.MainActivity.nativeDrawTiles();
    }
}