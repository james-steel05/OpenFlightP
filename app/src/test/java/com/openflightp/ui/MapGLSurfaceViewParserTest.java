package com.openflightp.ui;

import org.junit.Test;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;

/**
 * Unit tests for the package-private {@code parseCameraState} helper
 * on {@link MapGLSurfaceView}. The helper turns the status string
 * returned by the native engine ({@code nativeCameraState()}) into a
 * {@code {lat, lon, zoom}} array that the pinch-zoom gesture handler
 * reads once per {@code onScaleBegin} callback.
 *
 * <p>These tests run in the JVM unit-test source set (no Android
 * runtime) — the engine's output format is a fixed string, so the
 * parser can be exercised without the GL surface or the
 * GLSurfaceView constructor.
 */
public class MapGLSurfaceViewParserTest {

    // The C++ side writes:
    //   snprintf(buf, ..., "lat=%.4f lon=%.4f zoom=%.2f vw=%u vh=%u",
    //            s.lat, s.lon, s.zoom, s.viewportW, s.viewportH);

    @Test
    public void parseCameraState_returnsThreeFieldsForTypicalString() {
        final double[] s = MapGLSurfaceView.parseCameraState(
                "lat=-25.7333 lon=27.8833 zoom=10.50 vw=1080 vh=2400");
        assertNotNull(s);
        assertArrayEquals(new double[] { -25.7333, 27.8833, 10.50 },
                          new double[] { s[0], s[1], s[2] }, 1e-6);
    }

    @Test
    public void parseCameraState_handlesNegativeLatAndLon() {
        final double[] s = MapGLSurfaceView.parseCameraState(
                "lat=-33.0000 lon=-70.0000 zoom=8.00 vw=720 vh=1280");
        assertNotNull(s);
        assertArrayEquals(new double[] { -33.0, -70.0, 8.0 },
                          new double[] { s[0], s[1], s[2] }, 1e-6);
    }

    @Test
    public void parseCameraState_handlesFloatZoomAndEdgeViewport() {
        // vw / vh are uint; max unsigned 32-bit is 4294967295.
        final double[] s = MapGLSurfaceView.parseCameraState(
                "lat=0.0001 lon=179.9999 zoom=14.99 vw=4294967295 vh=1");
        assertNotNull(s);
        assertArrayEquals(new double[] { 0.0001, 179.9999, 14.99 },
                          new double[] { s[0], s[1], s[2] }, 1e-6);
    }

    @Test
    public void parseCameraState_returnsNullForEngineNotReady() {
        // Engine returns this literal string before initGl completes.
        assertNull(MapGLSurfaceView.parseCameraState("engine-not-ready"));
    }

    @Test
    public void parseCameraState_returnsNullForNullAndEmpty() {
        assertNull(MapGLSurfaceView.parseCameraState(null));
        assertNull(MapGLSurfaceView.parseCameraState(""));
    }

    @Test
    public void parseCameraState_returnsNullForMalformedString() {
        // Missing fields → parseTaggedDouble returns NaN → caller returns null.
        assertNull(MapGLSurfaceView.parseCameraState(
                "not a camera state at all"));
    }

    @Test
    public void parseCameraState_returnsNullForPartialFields() {
        // Only lat is present; lon/zoom cannot be parsed.
        assertNull(MapGLSurfaceView.parseCameraState("lat=-25.7333"));
    }

    @Test
    public void parseCameraState_handlesZeroZoom() {
        // The engine clamps zoom to [kMinZoom=5, kMaxZoom=15] in
        // setCamera, but the *status string* echoes whatever the
        // internal state is. Make sure the parser doesn't choke on
        // boundary values it might see during a pinch-out past the
        // min zoom (the engine would write 5.00 in that case, but
        // we don't want to bind the parser to that contract).
        final double[] s = MapGLSurfaceView.parseCameraState(
                "lat=0.0000 lon=0.0000 zoom=0.00 vw=1080 vh=2400");
        assertNotNull(s);
        assertArrayEquals(new double[] { 0.0, 0.0, 0.0 },
                          new double[] { s[0], s[1], s[2] }, 1e-6);
    }
}
