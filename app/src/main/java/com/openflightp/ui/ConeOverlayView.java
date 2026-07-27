package com.openflightp.ui;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.util.AttributeSet;
import android.view.View;

/**
 * Forward proximity cone drawn over the GL surface.
 *
 * <p>Stores 3 lat/lon corners (the ownship position + two
 * edges 5 nm out at ±30°). On every call to {@link
 * #recompute}, each corner is projected to screen pixels via
 * the supplied {@link Projector} (which delegates to
 * {@code MainActivity.nativeLatLonToScreen}, which honours
 * the heading-up rotation). Drawn as a closed {@link Path}
 * with stroke-only paint — no fill.
 *
 * <p>When {@link #setConeFromOwnship} hasn't been called (no
 * GPS fix yet), the cone is hidden.
 */
public class ConeOverlayView extends View {

    /** Lat/lon → screen-pixel projector. Set via
     *  {@link #setProjector}. */
    public interface Projector {
        float[] project(double lat, double lon);
    }

    private static final int COLOR_CONE = Color.argb(0xE6, 0x00, 0xC8, 0x53);
    private static final float STROKE_DP = 4f;

    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    {
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setColor(COLOR_CONE);
        strokePaint.setStrokeWidth(STROKE_DP);
    }
    private final Path conePath = new Path();
    private final double[] cornerLat = new double[3]; // ownship apex + 2 far-edge ends
    private final double[] cornerLon = new double[3];
    private final float[] cornerPx = new float[6];    // 3 corners × 2 floats
    private boolean hasCone = false;
    private Projector projector = null;

    public ConeOverlayView(Context ctx) { super(ctx); }
    public ConeOverlayView(Context ctx, AttributeSet attrs) { super(ctx, attrs); }
    public ConeOverlayView(Context ctx, AttributeSet attrs, int d) {
        super(ctx, attrs, d);
    }

    public void setProjector(Projector p) {
        this.projector = p;
        recompute();
    }

    /** Compute the 3 lat/lon corners (ownship + 2 cone edges)
     *  from the given ownship pose. Distance is fixed at 5 nm.
     *  Heading comes from the ownship's reported compass /
     *  GPS-course value (already in degrees, 0=N, 90=E). */
    public void setConeFromOwnship(AlertEvaluator.OwnshipPose own) {
        if (!own.valid || projector == null) {
            hasCone = false;
            invalidate();
            return;
        }
        final double leftBearing  = own.headingDeg
                - AlertEvaluator.CONE_HALF_ANGLE_DEG;
        final double rightBearing = own.headingDeg
                + AlertEvaluator.CONE_HALF_ANGLE_DEG;
        final double[] left  = destinationPoint(
                own.lat, own.lon, leftBearing,
                AlertEvaluator.CONE_RANGE_M);
        final double[] right = destinationPoint(
                own.lat, own.lon, rightBearing,
                AlertEvaluator.CONE_RANGE_M);
        cornerLat[0] = own.lat;       cornerLon[0] = own.lon;       // ownship (apex)
        cornerLat[1] = left[0];       cornerLon[1] = left[1];       // left edge end
        cornerLat[2] = right[0];      cornerLon[2] = right[1];      // right edge end
        hasCone = true;
        recompute();
    }

    /** Drop any cached cone state so the next {@link
     *  #setConeFromOwnship} call rebuilds from the current
     *  ownship pose. Called when the user disables the cone
     *  toggle so a re-enable shows the cone at the live
     *  ownship position, not at the last-known position (which
     *  would appear "screen-locked" until the ownship catches
     *  up to the stale cached lat/lon). */
    public void clearCone() {
        hasCone = false;
        invalidate();
    }

    /** Re-project the stored corners via the projector. Called
     *  from {@code MainActivity.onRenderFrameCameraTick()} on
     *  every GL frame so the cone tracks pan/zoom/rotation. */
    public void recompute() {
        if (!hasCone || projector == null) return;
        for (int i = 0; i < 3; ++i) {
            final float[] p = projector.project(cornerLat[i], cornerLon[i]);
            if (p == null) {
                hasCone = false;
                invalidate();
                return;
            }
            cornerPx[i * 2]     = p[0];
            cornerPx[i * 2 + 1] = p[1];
        }
        // Cone = ownship apex (0) → left edge (1) → straight to right edge (2) → back to apex.
        // We draw a triangle: apex → left → right → apex.
        conePath.rewind();
        conePath.moveTo(cornerPx[0], cornerPx[1]);
        conePath.lineTo(cornerPx[2], cornerPx[3]);
        conePath.lineTo(cornerPx[4], cornerPx[5]);
        conePath.close();
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (!hasCone) return;
        canvas.drawPath(conePath, strokePaint);
    }

    // ---- Geometry primitive (same as AlertEvaluator; not shared to keep
    //      this View free of the evaluator dependency, and to allow the test
    //      to mock the evaluator separately if needed). ----

    private static final double EARTH_R_M = 6371000.0;
    private static double[] destinationPoint(double lat, double lon,
                                              double bearingDeg,
                                              double distanceM) {
        final double phi1 = Math.toRadians(lat);
        final double lam1 = Math.toRadians(lon);
        final double theta = Math.toRadians(bearingDeg);
        final double dR    = distanceM / EARTH_R_M;
        final double phi2 = Math.asin(
                Math.sin(phi1) * Math.cos(dR)
              + Math.cos(phi1) * Math.sin(dR) * Math.cos(theta));
        final double lam2 = lam1 + Math.atan2(
                Math.sin(theta) * Math.sin(dR) * Math.cos(phi1),
                Math.cos(dR) - Math.sin(phi1) * Math.sin(phi2));
        return new double[] {
                Math.toDegrees(phi2),
                Math.toDegrees(lam2)
        };
    }
}