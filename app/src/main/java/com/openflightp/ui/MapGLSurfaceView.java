package com.openflightp.ui;

import android.content.Context;
import android.opengl.GLSurfaceView;
import android.util.AttributeSet;
import android.view.GestureDetector;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;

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
 *   <li>{@code onScale}  -> {@code MainActivity.nativeEnqueueScale(factor)}</li>
 * </ul>
 *
 * <p>The native side converts screen-pixel distances to lat/lon deltas
 * using the camera's pixel-to-degree ratio ({@code 360.0 / (256 * 2^zoom)})
 * and clamps the zoom factor to {@code [kMinZoom, kMaxZoom]}.
 *
 * <p>This class is part of Step 8 — it wires the UI surface; the
 * native methods it calls are added in Task 8.
 */
public class MapGLSurfaceView extends GLSurfaceView {

    /** Detects scroll / fling / single-tap gestures. */
    private final GestureDetector gestureDetector;

    /** Detects pinch-zoom scale gestures. */
    private final ScaleGestureDetector scaleGestureDetector;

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
                // Must return true to receive subsequent events for this gesture.
                return true;
            }

            @Override
            public boolean onScroll(MotionEvent e1, MotionEvent e2,
                                    float distanceX, float distanceY) {
                // Forward pixel-space deltas. The native side converts to
                // lat/lon via the camera's pixel-to-degree ratio.
                com.openflightp.MainActivity.nativeEnqueueScroll((double) distanceX, (double) distanceY);
                return true;
            }
        });

        scaleGestureDetector = new ScaleGestureDetector(ctx, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
            @Override
            public boolean onScale(ScaleGestureDetector detector) {
                final float factor = detector.getScaleFactor();
                com.openflightp.MainActivity.nativeEnqueueScale((double) factor);
                return true;
            }
        });
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        // Order matters: ScaleGestureDetector first (it may consume the
        // event for pinch detection), then the GestureDetector for pan.
        final boolean scaleHandled = scaleGestureDetector.onTouchEvent(event);
        final boolean gestureHandled = gestureDetector.onTouchEvent(event);
        return scaleHandled || gestureHandled || super.onTouchEvent(event);
    }
}