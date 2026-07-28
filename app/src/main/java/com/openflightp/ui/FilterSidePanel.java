package com.openflightp.ui;

import android.app.Activity;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.CompoundButton;
import android.widget.FrameLayout;
import android.widget.TextView;

import androidx.appcompat.widget.SwitchCompat;

import com.openflightp.MainActivity;
import com.openflightp.R;

/**
 * Filter side-drawer. Inflates {@code view_filter_panel.xml} into
 * the activity's root {@link FrameLayout} on first show, animates
 * a slide-in from the right edge, and pushes each switch change
 * to the native engine via the JNI surface in MainActivity.
 *
 * <p>Layout groups, top-to-bottom:
 * <ol>
 *   <li>Airspace — single master switch (no per-class knobs; the
 *       user explicitly asked for airspace to be a single bundled
 *       toggle in the first cut).</li>
 *   <li>Obstacles — master + 9 per-class sub-rows
 *       (Tower / Monopole / Wind / Mast / Antenna / Pole / Chimney
 *        / Building / Pylon).</li>
 *   <li>Aerodromes / Helistops — one master each.</li>
 *   <li>Navaids — master + 5 per-class sub-rows
 *       (VOR / VOR-DME / DME / NDB / TACAN).</li>
 *   <li>Ownship — master.</li>
 * </ol>
 *
 * <p>Bit positions mirror the C++ side exactly — see
 * {@link #OBS_BIT_TOWER} etc. and the doc-comments on the JNI
 * surface in MainActivity.
 */
public final class FilterSidePanel {

    // -------------------------------------------------------------------
    // Layer / per-class bit positions — must match native-lib.cpp
    // -------------------------------------------------------------------

    /** Master layer bits. Order = Engine::LayerId. */
    public static final int LAYER_AIRSPACE    = 0;
    public static final int LAYER_OBSTACLES   = 1;
    public static final int LAYER_AERODROMES  = 2;
    public static final int LAYER_HELISTOPS   = 3;
    public static final int LAYER_NAVAIDS     = 4;
    public static final int LAYER_OWNSHIP     = 5;

    /** Per-obstacle-type bits. Order matches the row order in the layout. */
    public static final int OBS_BIT_TOWER    = 0;
    public static final int OBS_BIT_MONOPOLE = 1;
    public static final int OBS_BIT_WIND     = 2;
    public static final int OBS_BIT_MAST     = 3;
    public static final int OBS_BIT_ANTENNA  = 4;
    public static final int OBS_BIT_POLE     = 5;
    public static final int OBS_BIT_CHIMNEY  = 6;
    public static final int OBS_BIT_BUILDING = 7;
    public static final int OBS_BIT_PYLON    = 8;

    /** Per-navaid-type bits. */
    public static final int NAV_BIT_VOR    = 0;
    public static final int NAV_BIT_VORDME = 1;
    public static final int NAV_BIT_DME    = 2;
    public static final int NAV_BIT_NDB    = 3;
    public static final int NAV_BIT_TACAN  = 4;

    /** Per-aerodrome-type bits. */
    public static final int AER_BIT_AD = 0;
    public static final int AER_BIT_HP = 1;

    // -------------------------------------------------------------------
    // Swatch colours — match KeySidePanel so the two panels agree
    // visually. Copied here so the two panels stay independent of
    // each other's refactor.
    // -------------------------------------------------------------------

    private static final int COLOR_AIRSPACE   = 0x8000C8FF; // A/B/C/D/T cyan
    private static final int COLOR_OBSTACLES  = 0xFFFFA000; // generic amber (master)
    private static final int[] OBS_COLORS = {
        0xFFDC00DC, // tower
        0xFFFFA000, // monopole
        0xFF00FF64, // wind
        0xFFFF5000, // mast
        0xFF00C8FF, // antenna
        0xFFB4B4B4, // pole
        0xFF785028, // chimney
        0xFF646464, // building
        0xFFFFFF00, // pylon
    };
    private static final int COLOR_AERODROME  = 0xFF3DA1FF;
    private static final int COLOR_HELISTOP   = 0xFF3DFF8C; // placeholder
    private static final int COLOR_NAVAID     = 0xFF1B3D7A;
    private static final int COLOR_OWNSHIP    = 0xFFFFFFFF;
    // -------------------------------------------------------------------

    private final Activity activity;
    private final ViewGroup root;
    private final MainActivity main;
    private View panelView;
    private boolean showing = false;

    /**
     * Local "all on" state. The engine starts in "all on" by default
     * and the panel is the only writer, so this tracks what we last
     * pushed. The engine has its own atomic copy (see
     * Engine::layerMask_) which the panel trusts.
     */
    private int currentLayerMask = 0x3F;          // 6 layers, all on (terrain removed)
    private int currentObsMask   = 0xFFFFFFFF;     // 32 type bits, all on
    private int currentAerMask   = 0xFFFFFFFF;     // AD + HP, both on
    private int currentNavMask   = 0xFFFFFFFF;     // 32 type bits, all on

    /**
     * Re-entrancy guard. Set to true while we are programmatically
     * flipping sub-row switches (because the master switch changed
     * and we want to mirror its state into the children). The child
     * listener checks this flag at entry — if set, it just updates
     * its bit + pushes the mask, but does NOT try to re-sync the
     * master (which would cause an infinite loop). Single-thread
     * (UI thread) so no atomicity needed.
     */
    private boolean programmatic = false;

    /**
     * Sub-row switch refs, grouped by parent master. Held so the
     * master listener can flip them all in one walk. We index by
     * type bit so the listener can update the right bit and the
     * master can iterate in order.
     */
    private final java.util.Map<Integer, SwitchCompat> obstacleSwitches =
        new java.util.HashMap<>();
    private final java.util.Map<Integer, SwitchCompat> navaidSwitches =
        new java.util.HashMap<>();
    private SwitchCompat obstacleMaster = null;
    private SwitchCompat navaidMaster   = null;

    public FilterSidePanel(Activity activity, ViewGroup root) {
        this.activity = activity;
        this.root = root;
        this.main = (MainActivity) activity;
    }

    public boolean isShowing() {
        return showing;
    }

    public void show() {
        if (showing) return;
        if (panelView == null) {
            panelView = LayoutInflater.from(activity)
                    .inflate(R.layout.view_filter_panel, root, false);
            populateRows();
            wireDismiss();
        }
        root.addView(panelView);
        panelView.setVisibility(View.VISIBLE);
        final View panel = panelView.findViewById(R.id.filter_panel);
        final View scrim = panelView.findViewById(R.id.filter_panel_scrim);
        panel.measure(
            View.MeasureSpec.makeMeasureSpec(root.getWidth(), View.MeasureSpec.AT_MOST),
            View.MeasureSpec.makeMeasureSpec(root.getHeight(), View.MeasureSpec.AT_MOST));
        final int panelWidth = panel.getMeasuredWidth();
        panel.setTranslationX(panelWidth);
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

    public void hide() {
        if (!showing || panelView == null) return;
        final View panel = panelView.findViewById(R.id.filter_panel);
        final View scrim = panelView.findViewById(R.id.filter_panel_scrim);
        scrim.animate().alpha(0f).setDuration(180L).start();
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

    // -------------------------------------------------------------------
    // Row population
    // -------------------------------------------------------------------

    private void populateRows() {
        // ---- Airspace (single bundled toggle) ----
        setMaster(R.id.filter_row_airspace,
            COLOR_AIRSPACE, "Airspace",
            "All airspace classes (A/B/C/D/R/P/Q/G/T/W)",
            LAYER_AIRSPACE);

        // ---- Obstacles (master + 9 per-class) ----
        setMaster(R.id.filter_row_obstacles,
            COLOR_OBSTACLES, "Obstacles",
            "All obstacle types",
            LAYER_OBSTACLES);
        setSubRow(R.id.filter_row_obs_tower,    OBS_COLORS[0], "Tower",         OBS_BIT_TOWER);
        setSubRow(R.id.filter_row_obs_monopole, OBS_COLORS[1], "Monopole",      OBS_BIT_MONOPOLE);
        setSubRow(R.id.filter_row_obs_wind,     OBS_COLORS[2], "Wind turbine",  OBS_BIT_WIND);
        setSubRow(R.id.filter_row_obs_mast,     OBS_COLORS[3], "Mast",          OBS_BIT_MAST);
        setSubRow(R.id.filter_row_obs_antenna,  OBS_COLORS[4], "Antenna",       OBS_BIT_ANTENNA);
        setSubRow(R.id.filter_row_obs_pole,     OBS_COLORS[5], "Pole",          OBS_BIT_POLE);
        setSubRow(R.id.filter_row_obs_chimney,  OBS_COLORS[6], "Chimney",       OBS_BIT_CHIMNEY);
        setSubRow(R.id.filter_row_obs_building, OBS_COLORS[7], "Building",      OBS_BIT_BUILDING);
        setSubRow(R.id.filter_row_obs_pylon,    OBS_COLORS[8], "Pylon",         OBS_BIT_PYLON);

        // ---- Aerodromes / Helistops ----
        // Two independent masters; each one flips its own bit in the
        // per-type mask (Aerodromes→AD, Helistops→HP). The engine
        // gates the draw on the per-type bit inside visibleIds(), so
        // toggling either master is the only switch the user needs.
        setMaster(R.id.filter_row_aerodromes,
            COLOR_AERODROME, "Aerodromes",
            "AD facilities with ICAO code",
            LAYER_AERODROMES);
        setMaster(R.id.filter_row_helistops,
            COLOR_HELISTOP, "Helistops",
            "HP facilities (helipads)",
            LAYER_HELISTOPS);

        // ---- Navaids (master + 5 per-class) ----
        setMaster(R.id.filter_row_navaids,
            COLOR_NAVAID, "Navaids",
            "All navaid types",
            LAYER_NAVAIDS);
        setSubRow(R.id.filter_row_nav_vor,    COLOR_NAVAID, "VOR",     NAV_BIT_VOR);
        setSubRow(R.id.filter_row_nav_vordme, COLOR_NAVAID, "VOR-DME", NAV_BIT_VORDME);
        setSubRow(R.id.filter_row_nav_dme,    COLOR_NAVAID, "DME",     NAV_BIT_DME);
        setSubRow(R.id.filter_row_nav_ndb,    COLOR_NAVAID, "NDB",     NAV_BIT_NDB);
        setSubRow(R.id.filter_row_nav_tacan,  COLOR_NAVAID, "TACAN",   NAV_BIT_TACAN);

        // ---- Ownship ----
        setMaster(R.id.filter_row_ownship,
            COLOR_OWNSHIP, "Ownship",
            "White airplane icon (ownship_icon.png)",
            LAYER_OWNSHIP);
    }

    /**
     * Configure a master row (layer toggle). The switch is wired to
     * flip a single bit in currentLayerMask and push the new mask
     * through to the engine. Sub-rows in the same group are not
     * auto-updated here — the engine treats the master as a "show
     * this layer at all" gate, and the per-class bit is applied
     * within the layer. So a user can hide a layer entirely OR
     * hide just a subset of types within an enabled layer.
     */
    private void setMaster(int includeId, int swatchColor,
                           String title, String subtitle,
                           int layerBit) {
        final View row = panelView.findViewById(includeId);
        if (row == null) return;
        applyCommon(row, swatchColor, title, subtitle);
        final SwitchCompat sw = row.findViewById(R.id.filter_row_switch);
        if (sw == null) return;
        sw.setChecked((currentLayerMask & (1 << layerBit)) != 0);
        // Cache the master refs so the sub-row listeners can re-sync
        // the master after a child flip.
        if (includeId == R.id.filter_row_obstacles) {
            obstacleMaster = sw;
        } else if (includeId == R.id.filter_row_navaids) {
            navaidMaster = sw;
        }
        sw.setOnCheckedChangeListener((CompoundButton btn, boolean checked) -> {
            if (checked) currentLayerMask |= (1 << layerBit);
            else         currentLayerMask &= ~(1 << layerBit);
            main.nativeSetLayerMask(currentLayerMask);
            // Master forces children — but ONLY when the user
            // actually tapped the master. If this listener fires
            // because syncMasterFromChildren() set us programmatically
            // (programmatic==true), we must NOT walk the children,
            // or we'd overwrite the very child the user just
            // changed. The master↔child sync relies on this guard
            // to avoid a feedback loop.
            if (programmatic) return;
            if (layerBit == LAYER_OBSTACLES) {
                setAllChildren(obstacleSwitches, checked);
                currentObsMask = checked ? 0xFFFFFFFF : 0;
                main.nativeSetObstacleTypeFilter(currentObsMask);
            } else if (layerBit == LAYER_NAVAIDS) {
                setAllChildren(navaidSwitches, checked);
                currentNavMask = checked ? 0xFFFFFFFF : 0;
                main.nativeSetNavaidTypeFilter(currentNavMask);
            } else if (layerBit == LAYER_AERODROMES) {
                if (checked) currentAerMask |= (1 << AER_BIT_AD);
                else         currentAerMask &= ~(1 << AER_BIT_AD);
                main.nativeSetAerodromeTypeFilter(currentAerMask);
            } else if (layerBit == LAYER_HELISTOPS) {
                if (checked) currentAerMask |= (1 << AER_BIT_HP);
                else         currentAerMask &= ~(1 << AER_BIT_HP);
                main.nativeSetAerodromeTypeFilter(currentAerMask);
            }
        });
    }

    /**
     * Programmatically flip every switch in `group` to `checked`
     * without re-firing their listeners. We set the flag, call
     * setChecked, and unset the flag. The child's listener will
     * still run (CompoundButton fires even when you setChecked
     * programmatically), but the flag short-circuits the body.
     */
    private void setAllChildren(java.util.Map<Integer, SwitchCompat> group,
                                boolean checked) {
        programmatic = true;
        try {
            for (SwitchCompat child : group.values()) {
                if (child != null && child.isChecked() != checked) {
                    child.setChecked(checked);
                }
            }
        } finally {
            programmatic = false;
        }
    }

    /**
     * Recompute the master switch state from the children. Called
     * after a child flip; sets the master to ON if all children are
     * ON, OFF if all are OFF, or leaves it as-is for the mixed case
     * (SwitchCompat has no tri-state). Always guarded by the
     * `programmatic` flag so the master listener does not try to
     * re-flip the children (causing a loop).
     */
    private void syncMasterFromChildren(java.util.Map<Integer, SwitchCompat> group,
                                        SwitchCompat master) {
        if (master == null || group.isEmpty()) return;
        boolean anyOn = false;
        boolean anyOff = false;
        for (SwitchCompat child : group.values()) {
            if (child == null) continue;
            if (child.isChecked()) anyOn = true;
            else                  anyOff = true;
            if (anyOn && anyOff) break;
        }
        final boolean want = anyOn && !anyOff; // all on
        if (master.isChecked() != want) {
            programmatic = true;
            try {
                master.setChecked(want);
            } finally {
                programmatic = false;
            }
        }
    }

    /**
     * Configure a per-class sub-row (obstacle / navaid type). The
     * switch flips a single bit in the per-type mask and pushes
     * the new mask to the engine. The master switch in the same
     * group is independent — turning off the master hides the
     * whole layer regardless of the per-class bits.
     */
    private void setSubRow(int includeId, int swatchColor,
                           String title, int typeBit) {
        final View row = panelView.findViewById(includeId);
        if (row == null) return;
        applyCommon(row, swatchColor, title, "");
        final SwitchCompat sw = row.findViewById(R.id.filter_row_switch);
        if (sw == null) return;
        // We do not know up front whether this row is for an
        // obstacle or a navaid — pick by resource id.
        final boolean isNavaid = (includeId == R.id.filter_row_nav_vor
            || includeId == R.id.filter_row_nav_vordme
            || includeId == R.id.filter_row_nav_dme
            || includeId == R.id.filter_row_nav_ndb
            || includeId == R.id.filter_row_nav_tacan);
        if (isNavaid) {
            navaidSwitches.put(typeBit, sw);
            sw.setChecked((currentNavMask & (1 << typeBit)) != 0);
            sw.setOnCheckedChangeListener((CompoundButton btn, boolean checked) -> {
                if (checked) currentNavMask |= (1 << typeBit);
                else         currentNavMask &= ~(1 << typeBit);
                main.nativeSetNavaidTypeFilter(currentNavMask);
                // Children→master: if the user did not initiate
                // this flip (i.e. it came from the master listener
                // mirroring itself), skip the resync — the flag
                // guards against a master→child→master loop.
                if (!programmatic) {
                    syncMasterFromChildren(navaidSwitches, navaidMaster);
                }
            });
        } else {
            obstacleSwitches.put(typeBit, sw);
            sw.setChecked((currentObsMask & (1 << typeBit)) != 0);
            sw.setOnCheckedChangeListener((CompoundButton btn, boolean checked) -> {
                if (checked) currentObsMask |= (1 << typeBit);
                else         currentObsMask &= ~(1 << typeBit);
                main.nativeSetObstacleTypeFilter(currentObsMask);
                if (!programmatic) {
                    syncMasterFromChildren(obstacleSwitches, obstacleMaster);
                }
            });
        }
    }

    private void applyCommon(View row, int swatchColor,
                             String title, String subtitle) {
        final View swatch = row.findViewById(R.id.filter_row_swatch);
        final TextView titleView    = row.findViewById(R.id.filter_row_title);
        final TextView subtitleView = row.findViewById(R.id.filter_row_subtitle);
        if (swatch != null) {
            swatch.setBackgroundTintList(
                android.content.res.ColorStateList.valueOf(swatchColor));
        }
        if (titleView != null)    titleView.setText(title);
        if (subtitleView != null) subtitleView.setText(subtitle);
    }

    private void wireDismiss() {
        panelView.findViewById(R.id.filter_panel_close)
                .setOnClickListener(v -> hide());
        panelView.findViewById(R.id.filter_panel_scrim)
                .setOnClickListener(v -> hide());
    }
}
