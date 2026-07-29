package com.openflightp.ui;

import android.app.Activity;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.FrameLayout;
import android.widget.TextView;

import androidx.core.content.ContextCompat;

import com.openflightp.R;

/**
 * Key / legend side-drawer. Inflates {@code view_key_panel.xml} into
 * the activity's root {@link FrameLayout} and animates a slide-in
 * from the right edge when shown. Tapping the scrim (the dimmed area
 * to the left of the panel) or the close button dismisses it.
 *
 * <p>The panel content is a static catalogue of colours and symbols
 * the engine draws — airspace classes, obstacle types, aerodrome /
 * helistop / navaid / ownship legend. The swatch tints
 * mirror the engine's colour tables in {@code AirspaceRenderer.cpp}
 * and {@code ObstacleStore.cpp} so the legend matches what the user
 * actually sees on the map. The tint source-of-truth is the engine
 * — when an engine colour changes, this file's
 * {@link #AIRSPACE_COLORS} / {@link #OBSTACLE_COLORS} maps must be
 * updated to match.
 *
 * <p>Ponytail note: keep this class a single static helper — no
 * per-instance state beyond the inflated view. There's no need for
 * lifecycle hooks beyond the scrim tap / close button because the
 * activity is single-screen and the panel is dismissed on every
 * visibility change.
 */
public final class KeySidePanel {

    /** Airspace class char → ARGB. Mirrors AirspaceRenderer.cpp fillFor(). */
    private static final int[] AIRSPACE_COLORS = new int[] {
        0x80E53935, // A — red
        0x801976D2, // B — dark blue
        0x809C27B0, // C — deep purple
        0x8003A9F4, // D — light blue
        0x808B0000, // R — dark red (restricted)
        0x80E53935, // P — red (same as A)
        0x80F57C00, // Q — orange (danger)
        0x80689F38, // G — olive green (NOT the downloads-box green)
        0x80BA68C8, // T — lavender (TMA)
        0x80B4B4B4, // W — grey
    };
    // ponytail: alpha 0x80 is chosen for panel readability, not engine
    // fidelity — the engine uses 32/255 for the airspace fill so the
    // underlying map shows through. The Key swatch needs to read as
    // "this colour" at a glance; 50% over the dark panel is enough.
    // If we ever need exact alpha parity, lift the engine's kFillAlpha
    // constant into a JNI accessor and read it here.

    /** Obstacle key → ARGB. Mirrors ObstacleStore.cpp kKeys[]. */
    private static final int[] OBSTACLE_COLORS = new int[] {
        0xFFDC00DC, // tower
        0xFFFFA000, // monopole
        0xFF00FF64, // wind
        0xFFFF5000, // mast
        0xFF00C8FF, // antenna
        0xFFB4B4B4, // pole
        0xFF785028, // chimney
        0xFF646464, // building
        0xFFFFFF00, // pylon / power / transmission
    };

    /** Aerodrome / helistop swatch colour — blue tick-circle body. */
    private static final int COLOR_AERODROME  = 0xFF3DA1FF; // u_blue = (0.24, 0.63, 1.00)
    private static final int COLOR_HELISTOP   = 0xFF3DFF8C; // placeholder green — see note
    private static final int COLOR_NAVAID     = 0xFF1B3D7A; // dark blue — rose outline
    private static final int COLOR_OWNSHIP    = 0xFFFFFFFF; // white — airplane icon (ownship_icon.png)
    // ponytail: COLOR_HELISTOP is a placeholder. The current engine
    // draws helistops with the same blue tick-circle as aerodromes;
    // the green-hue idea is mentioned in AerodromeStore.cpp as a
    // future-distinction. If/when the renderer adds the green variant,
    // update this constant. Key now documents the SHAPE difference
    // (square vs circle) in the row subtitle.

    private final Activity activity;
    private final ViewGroup root;
    private View panelView;
    private boolean showing = false;

    public KeySidePanel(Activity activity, ViewGroup root) {
        this.activity = activity;
        this.root = root;
    }

    /** True while the panel is on-screen. */
    public boolean isShowing() {
        return showing;
    }

    /**
     * Show the panel. Idempotent — calling while already showing is
     * a no-op. Inflates the layout lazily on the first call.
     */
    public void show() {
        if (showing) return;
        if (panelView == null) {
            panelView = LayoutInflater.from(activity)
                    .inflate(R.layout.view_key_panel, root, false);
            populateRows();
            wireDismiss();
        }
        root.addView(panelView);
        panelView.setVisibility(View.VISIBLE);
        // Slide-in animation: the panel child is offset to its own
        // width (off the right edge) and animates to 0. The scrim
        // fades 0 → 0x80 alpha in parallel.
        final View panel = panelView.findViewById(R.id.key_panel);
        final View scrim = panelView.findViewById(R.id.key_panel_scrim);
        final int width = panel.getWidth();
        // Pre-measure so the first frame doesn't show it at 0 width
        // if the parent hasn't laid out yet.
        panel.measure(
            View.MeasureSpec.makeMeasureSpec(root.getWidth(), View.MeasureSpec.AT_MOST),
            View.MeasureSpec.makeMeasureSpec(root.getHeight(), View.MeasureSpec.AT_MOST));
        final int panelWidth = panel.getMeasuredWidth();
        panel.setTranslationX(panelWidth > 0 ? panelWidth : width);
        scrim.setAlpha(0f);
        panel.animate()
                .translationX(0f)
                .setDuration(220L)
                .setInterpolator(new DecelerateInterpolator(1.5f))
                .start();
        scrim.animate()
                .alpha(1f)
                .setDuration(220L)
                .start();
        showing = true;
    }

    /**
     * Hide the panel. Idempotent. Animates a slide-out to the right
     * and removes the view from the root on completion.
     */
    public void hide() {
        if (!showing || panelView == null) return;
        final View panel = panelView.findViewById(R.id.key_panel);
        final View scrim = panelView.findViewById(R.id.key_panel_scrim);
        scrim.animate()
                .alpha(0f)
                .setDuration(180L)
                .start();
        panel.animate()
                .translationX(panel.getWidth())
                .setDuration(180L)
                .withEndAction(() -> {
                    panelView.setVisibility(View.GONE);
                    root.removeView(panelView);
                })
                .start();
        showing = false;
    }

    /**
     * Populate every {@code <include>} row with a swatch tint, title,
     * and subtitle. Each row's include id matches the field name in
     * the swatch table so we can index the arrays directly.
     */
    private void populateRows() {
        // ---- Airspace (class char → title) ----
        setRow(R.id.key_row_A,  AIRSPACE_COLORS[0], "Class A", "Controlled — high-altitude");
        setRow(R.id.key_row_B,  AIRSPACE_COLORS[1], "Class B", "Controlled — high-altitude");
        setRow(R.id.key_row_C,  AIRSPACE_COLORS[2], "Class C", "Controlled — radar");
        setRow(R.id.key_row_D,  AIRSPACE_COLORS[3], "Class D", "Controlled — tower");
        setRow(R.id.key_row_R,  AIRSPACE_COLORS[4], "Class R", "Restricted — permission required");
        setRow(R.id.key_row_P,  AIRSPACE_COLORS[5], "Class P", "Prohibited — no entry");
        setRow(R.id.key_row_Q,  AIRSPACE_COLORS[6], "Class Q", "Danger — hazardous activity");
        setRow(R.id.key_row_G,  AIRSPACE_COLORS[7], "Class G", "Glider / uncontrolled");
        setRow(R.id.key_row_T,  AIRSPACE_COLORS[8], "TMA",     "Terminal control area");
        setRow(R.id.key_row_W,  AIRSPACE_COLORS[9], "Class W", "Other / unknown");

        // ---- Obstacles ----
        setRow(R.id.key_row_tower,    OBSTACLE_COLORS[0], "Tower",      "Telecom / broadcast");
        setRow(R.id.key_row_monopole, OBSTACLE_COLORS[1], "Monopole",   "Single-pole telecom");
        setRow(R.id.key_row_wind,     OBSTACLE_COLORS[2], "Wind turbine","Renewable energy");
        setRow(R.id.key_row_mast,     OBSTACLE_COLORS[3], "Mast",       "Antenna support");
        setRow(R.id.key_row_antenna,  OBSTACLE_COLORS[4], "Antenna",    "Standalone antenna");
        setRow(R.id.key_row_pole,     OBSTACLE_COLORS[5], "Pole",       "Utility / distribution");
        setRow(R.id.key_row_chimney,  OBSTACLE_COLORS[6], "Chimney",    "Industrial stack");
        setRow(R.id.key_row_building, OBSTACLE_COLORS[7], "Building",   "Tall structure");
        setRow(R.id.key_row_pylon,    OBSTACLE_COLORS[8], "Pylon",      "Power-line support");

        // ---- Obstacle label format explainer ----
        // Engine renders the label as "<elevMSL_ft>(<heightAGL_ft>)"
        // e.g. "11916(689)" — no unit suffix, no "FT" or "AGL" text
        // (units are implied). Labels only appear at zoom >= 15.
        // See ObstacleRenderer.cpp drawLabels() around the snprintf.
        setExplainerRow(R.id.key_row_label_format,
            "1234(123)",
            "Labels show elevation MSL ft + height AGL ft. Visible at zoom ≥ 15.");

        // ---- Aerodromes / helistops ----
        setRow(R.id.key_row_aerodrome, COLOR_AERODROME, "Aerodrome",
            "Blue circle with cardinal ticks, white strike. ICAO label above.");
        setRow(R.id.key_row_helistop, COLOR_HELISTOP, "Helistop",
            "Same blue tick-circle; H type in source. ICAO label above.");

        // ---- Navaids ----
        setRow(R.id.key_row_vor,    COLOR_NAVAID, "VOR",
            "Compass rose with hexagon centre. Ident label below.");
        setRow(R.id.key_row_vordme, COLOR_NAVAID, "VOR-DME",
            "Compass rose with hexagon centre. Ident + freq label.");
        setRow(R.id.key_row_dme,    COLOR_NAVAID, "DME",
            "Compass rose with hexagon centre. No bearing info.");
        setRow(R.id.key_row_ndb,    COLOR_NAVAID, "NDB",
            "Compass rose with filled-disc centre. kHz label.");
        setRow(R.id.key_row_tacan,  COLOR_NAVAID, "TACAN",
            "Compass rose with filled-disc centre. Military DME.");

        // ---- Ownship ----
        setRow(R.id.key_row_ownship, COLOR_OWNSHIP, "Ownship",
            "White airplane icon (ownship_icon.png). Position from GPS when available.");
    }

    /**
     * Tint a single row's swatch and set its title + subtitle.
     * The {@code include} gives each row's outer LinearLayout a
     * stable id; we look up the swatch / title / subtitle by their
     * inner ids (which are duplicated across includes — they always
     * resolve against the first instance, but every instance shares
     * the same lookups so all rows populate correctly).
     */
    private void setRow(int includeId, int swatchColor,
                        String title, String subtitle) {
        final View row = panelView.findViewById(includeId);
        if (row == null) return;
        final View swatch = row.findViewById(R.id.key_row_swatch);
        final TextView titleView    = row.findViewById(R.id.key_row_title);
        final TextView subtitleView = row.findViewById(R.id.key_row_subtitle);
        if (swatch != null) {
            swatch.setBackgroundTintList(
                android.content.res.ColorStateList.valueOf(swatchColor));
        }
        if (titleView != null)    titleView.setText(title);
        if (subtitleView != null) subtitleView.setText(subtitle);
    }

    /**
     * Populate a swatch-less explainer row (item_key_explainer_row).
     * Same lookups as {@link #setRow} but the swatch View is
     * absent, so only the title + subtitle get touched.
     */
    private void setExplainerRow(int includeId, String title, String subtitle) {
        final View row = panelView.findViewById(includeId);
        if (row == null) return;
        final TextView titleView    = row.findViewById(R.id.key_row_title);
        final TextView subtitleView = row.findViewById(R.id.key_row_subtitle);
        if (titleView != null)    titleView.setText(title);
        if (subtitleView != null) subtitleView.setText(subtitle);
    }
    private void wireDismiss() {
        panelView.findViewById(R.id.key_panel_close)
                .setOnClickListener(v -> hide());
        panelView.findViewById(R.id.key_panel_scrim)
                .setOnClickListener(v -> hide());
    }
}
