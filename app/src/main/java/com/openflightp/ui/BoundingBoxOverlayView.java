package com.openflightp.ui;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.util.AttributeSet;
import android.view.View;

/**
 * Translucent overlay drawn over the MapGLSurfaceView with two roles:
 *
 * <ol>
 *   <li><b>Drag preview</b> — while the user is dragging a new bbox
 *       to define a download region, paints a blue (#400078FF) fill
 *       with a dashed white border. Driven by
 *       {@link #setSelection(float, float, float, float)} from the
 *       MainActivity touch interceptor while in selection mode.</li>
 *   <li><b>Persistent highlight</b> — when a saved download is set
 *       as active, paints a green (#4000C853) fill with a solid
 *       green (#FF00C853) border. Driven by
 *       {@link #setPersistentBbox(double, double, double, double)},
 *       which stores the lat/lon bounds and re-projects them via the
 *       supplied {@link Projector} on each repaint — so the
 *       highlight tracks the camera as the user pans / zooms.</li>
 * </ol>
 *
 * <p>Drag preview and persistent highlight are mutually exclusive:
 * the drag flow always wins, and a successful drag replaces any
 * previous persistent highlight with the new region.
 */
public class BoundingBoxOverlayView extends View {

    /**
     * Lat/lon → screen-pixel projector. MainActivity supplies this
     * so the overlay doesn't need a JNI handle of its own. The
     * projector must be safe to call from {@code onDraw}; in
     * practice we re-project on each camera change and cache the
     * screen rect, so {@code onDraw} never blocks on JNI.
     */
    public interface Projector {
        /**
         * Project a (lat, lon) point to view-pixel coordinates.
         * Returns null if the point is behind the camera / outside
         * the visible viewport (in which case the persistent
         * bbox is not drawn).
         */
        float[] project(double lat, double lon);
    }

    // ---- Drag-preview paints --------------------------------------------

    private final Paint borderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    {
        borderPaint.setStyle(Paint.Style.STROKE);
        borderPaint.setStrokeWidth(3.0f);
        borderPaint.setColor(Color.WHITE);
        borderPaint.setPathEffect(new android.graphics.DashPathEffect(
                new float[]{12.0f, 6.0f}, 0 /* phase */));
    }

    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    {
        fillPaint.setStyle(Paint.Style.FILL);
        // Blue, ~16% alpha. The pre-existing drag preview look.
        fillPaint.setColor(Color.argb(40, 0, 120, 255));
    }

    private final Paint labelPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    {
        labelPaint.setColor(Color.WHITE);
        labelPaint.setTextSize(28.0f);
        labelPaint.setShadowLayer(2.0f, 1.0f, 1.0f, Color.BLACK);
    }

    // ---- Persistent-highlight paints (green, matches airspaces feel) ----
    // Alpha 0x40 / 255 ≈ 0.25 — heavier than the airspaces' 32/255
    // (~0.125) because the highlight has no parallel outline layer
    // to give it visual weight, and we want it to read as a
    // "selection" rather than blend into the map. The 0xFF solid
    // border gives it the airspace-style edge contrast.

    private static final int HIGHLIGHT_FILL    = Color.argb(0x40, 0x00, 0xC8, 0x53);
    private static final int HIGHLIGHT_BORDER  = Color.argb(0xFF, 0x00, 0xC8, 0x53);

    private final Paint persistFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    {
        persistFillPaint.setStyle(Paint.Style.FILL);
        persistFillPaint.setColor(HIGHLIGHT_FILL);
    }

    private final Paint persistBorderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    {
        persistBorderPaint.setStyle(Paint.Style.STROKE);
        persistBorderPaint.setStrokeWidth(4.0f);
        persistBorderPaint.setColor(HIGHLIGHT_BORDER);
    }

    /**
     * The four projected screen-space corners of the persistent
     * bbox, in TL, TR, BR, BL order. Drawn as a rotated polygon
     * (fill + outline) rather than an AABB rect so the highlight
     * stays locked to the underlying geography in heading-up mode
     * — the AABB would visibly drift from the true bbox on screen
     * as the world rotates.
     */
    private final float[] persistCorners = new float[8];
    private final Path persistPath = new Path();

    // ---- State -----------------------------------------------------------

    /** Lat/lon annotation strings for the four corners (drag mode). */
    private String labelN  = "";
    private String labelS  = "";

    /** Live drag-mode selection rectangle in view-pixel coordinates. */
    private final RectF selRect = new RectF();

    /** Drag mode is active. */
    private boolean active = false;

    /** Persistent highlight: lat/lon bounds. NaN = no highlight. */
    private double persistMinLat = Double.NaN;
    private double persistMinLon = Double.NaN;
    private double persistMaxLat = Double.NaN;
    private double persistMaxLon = Double.NaN;

    /** Persistent-highlight screen-space rect (cached from last project). */
    private final RectF persistRect = new RectF();
    private boolean persistValid = false;

    /** Lat/lon → screen projector. Null disables the persistent path. */
    private Projector projector = null;

    public BoundingBoxOverlayView(Context ctx) { super(ctx); }
    public BoundingBoxOverlayView(Context ctx, AttributeSet attrs) { super(ctx, attrs); }
    public BoundingBoxOverlayView(Context ctx, AttributeSet attrs, int defStyleAttr) {
        super(ctx, attrs, defStyleAttr);
    }

    // ---- Drag-preview API -----------------------------------------------

    /**
     * Activate or deactivate the drag-selection overlay.
     * When deactivated, the dashed drag rectangle is hidden. The
     * persistent highlight (if any) is unaffected by this flag.
     */
    public void setActive(boolean a) {
        if (active != a) {
            active = a;
            // The view is visible whenever EITHER mode has something
            // to draw. toggleVisibility() recomputes the combined
            // state so we don't flash off briefly.
            toggleVisibility();
            invalidate();
        }
    }

    /** Returns true when drag-selection mode is active. */
    public boolean isActive() { return active; }

    /**
     * Update the live drag rectangle from two corner points in
     * view-pixel coordinates. Either point may be the top-left or
     * bottom-right — the RectF normalises internally.
     */
    public void setSelection(float sx, float sy, float ex, float ey) {
        selRect.set(
                Math.min(sx, ex), Math.min(sy, ey),
                Math.max(sx, ex), Math.max(sy, ey));
        invalidate();
    }

    /** Clear the current drag-mode selection rectangle. */
    public void clearSelection() {
        selRect.setEmpty();
        labelN = labelS = "";
        invalidate();
    }

    public void setCornerLabels(String nw, String sw, String ne, String se) {
        labelN = nw + " — " + ne;
        labelS = sw + " — " + se;
        invalidate();
    }

    public void setCornerLabelsSimple(String nwLatLon, String seLatLon) {
        labelN = nwLatLon;
        labelS = seLatLon;
        invalidate();
    }

    // ---- Persistent-highlight API ---------------------------------------

    /**
     * Set the lat/lon projector used to position the persistent
     * bbox on screen. Pass null to disable the persistent path
     * (e.g. during the drag flow, where the dashed preview
     * dominates). MainActivity supplies a thin JNI adapter.
     */
    public void setProjector(Projector p) {
        this.projector = p;
        recomputePersistRect();
        toggleVisibility();
        invalidate();
    }

    /**
     * Show a green translucent bbox at the given lat/lon corners.
     * The view re-projects the corners via the {@link Projector} on
     * every camera change (call {@link #recomputePersistRect()}
     * after pan/zoom). Pass NaN bounds to clear.
     */
    public void setPersistentBbox(double minLat, double minLon,
                                  double maxLat, double maxLon) {
        this.persistMinLat = minLat;
        this.persistMinLon = minLon;
        this.persistMaxLat = maxLat;
        this.persistMaxLon = maxLon;
        recomputePersistRect();
        toggleVisibility();
        invalidate();
    }

    /** Clear the persistent highlight. */
    public void clearPersistentBbox() {
        setPersistentBbox(Double.NaN, Double.NaN, Double.NaN, Double.NaN);
    }

    /**
     * Re-project the persistent bbox from lat/lon into screen
     * coordinates. Call after every camera change (pan / zoom /
     * rotation). Cheap; just 4 JNI projections through the
     * supplied {@link Projector}. Stores both the four projected
     * corners (for the rotated-rectangle draw) and the AABB
     * (for the degenerate-rect sanity check + View visibility).
     */
    public void recomputePersistRect() {
        persistValid = false;
        if (projector == null) return;
        if (Double.isNaN(persistMinLat) || Double.isNaN(persistMaxLat)) return;
        // TL, TR, BR, BL — geographic north is up so the
        // "maxLat" corner is the top of the bbox, "minLat" the
        // bottom; "minLon" left, "maxLon" right.
        final float[] tl = projector.project(persistMaxLat, persistMinLon);
        final float[] tr = projector.project(persistMaxLat, persistMaxLon);
        final float[] br = projector.project(persistMinLat, persistMaxLon);
        final float[] bl = projector.project(persistMinLat, persistMinLon);
        if (tl == null || tr == null || br == null || bl == null) return;
        persistCorners[0] = tl[0]; persistCorners[1] = tl[1];
        persistCorners[2] = tr[0]; persistCorners[3] = tr[1];
        persistCorners[4] = br[0]; persistCorners[5] = br[1];
        persistCorners[6] = bl[0]; persistCorners[7] = bl[1];
        // AABB of the four corners — used for the sanity check
        // (reject degenerate / 1-px slivers) and for View
        // visibility. The actual fill + outline use the
        // rotated-rectangle path so the highlight stays locked
        // to the map in heading-up mode.
        final float xMin = Math.min(Math.min(tl[0], tr[0]),
                                    Math.min(br[0], bl[0]));
        final float xMax = Math.max(Math.max(tl[0], tr[0]),
                                    Math.max(br[0], bl[0]));
        final float yMin = Math.min(Math.min(tl[1], tr[1]),
                                    Math.min(br[1], bl[1]));
        final float yMax = Math.max(Math.max(tl[1], tr[1]),
                                    Math.max(br[1], bl[1]));
        if (xMax - xMin < 1f || yMax - yMin < 1f) return;
        persistRect.set(xMin, yMin, xMax, yMax);
        // Build the rotated-rectangle path: TL → TR → BR → BL → close.
        persistPath.rewind();
        persistPath.moveTo(persistCorners[0], persistCorners[1]);
        persistPath.lineTo(persistCorners[2], persistCorners[3]);
        persistPath.lineTo(persistCorners[4], persistCorners[5]);
        persistPath.lineTo(persistCorners[6], persistCorners[7]);
        persistPath.close();
        persistValid = true;
    }

    // ---- Drawing --------------------------------------------------------

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);

        // Drag mode wins — paint the dashed preview on top of any
        // persistent highlight so the user sees the live drag.
        if (active && !selRect.isEmpty()) {
            canvas.drawRect(selRect, fillPaint);
            canvas.drawRect(selRect, borderPaint);
            if (!labelN.isEmpty()) {
                float lx = selRect.left + 4.0f;
                float ty = selRect.top  - labelPaint.getTextSize() - 4.0f;
                if (ty < labelPaint.getTextSize()) ty = selRect.top + 4.0f;
                canvas.drawText(labelN, lx, ty, labelPaint);
            }
            if (!labelS.isEmpty()) {
                canvas.drawText(labelS, selRect.left + 4.0f,
                        selRect.bottom - 4.0f, labelPaint);
            }
            return;
        }

        // Otherwise: paint the persistent highlight if any. Use
        // the four projected corners (a rotated rectangle on
        // screen) rather than the AABB so the highlight stays
        // locked to the map in heading-up mode. The AABB would
        // visibly grow and drift from the true bbox as the
        // world rotates.
        if (persistValid) {
            canvas.drawPath(persistPath, persistFillPaint);
            canvas.drawPath(persistPath, persistBorderPaint);
        }
    }

    /**
     * The view is visible whenever either the drag preview is
     * active or the persistent highlight has a valid rect.
     * Hide when both are off so the View is a no-op paint.
     */
    private void toggleVisibility() {
        final boolean wantVisible = active || persistValid;
        setVisibility(wantVisible ? VISIBLE : INVISIBLE);
    }
}
