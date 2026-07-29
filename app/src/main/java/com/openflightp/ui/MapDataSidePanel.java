package com.openflightp.ui;

import android.app.Activity;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.FrameLayout;
import android.widget.TextView;

import com.openflightp.MainActivity;
import com.openflightp.R;

/**
 * Map Data / About side-drawer. Inflates {@code view_map_data_panel.xml}
 * into the activity's root {@link FrameLayout} and animates a slide-in
 * from the right edge when shown. Tapping the scrim (the dimmed area
 * to the left of the panel) or the close button dismisses it.
 *
 * <p>Content is the per-source attribution required by the upstream
 * data licences (OSM, OpenFlightMaps / openAIP, SACAA), plus the
 * project's own-source statement for the first-party ownship icon
 * and the rendering engine. The per-source snapshot / packaging date
 * comes from {@link MainActivity#nativeDataSources()} so it always
 * matches whatever is bundled in the current APK — no risk of the
 * Java side drifting away from the C++ side.
 *
 * <p>Style pattern mirrors {@link KeySidePanel}: same root IDs
 * ({@code _panel_root}, {@code _panel_scrim}, {@code _panel},
 * {@code _panel_close}) so the same slide-in / scrim-fade animation
 * could be lifted into a shared base class if a third panel ever
 * needs the same treatment. For now both are short enough that the
 * duplication is cheaper than the abstraction.
 */
public final class MapDataSidePanel {

    private final Activity activity;
    private final ViewGroup root;
    private View panelView;
    private boolean showing = false;

    public MapDataSidePanel(Activity activity, ViewGroup root) {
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
                    .inflate(R.layout.view_map_data_panel, root, false);
            populate();
            wireDismiss();
        }
        root.addView(panelView);
        panelView.setVisibility(View.VISIBLE);
        // Same slide-in pattern as KeySidePanel. Panel child is
        // measured off the right edge and animated to 0; scrim
        // fades 0 → 0x80 alpha in parallel.
        final View panel = panelView.findViewById(R.id.map_data_panel);
        final View scrim = panelView.findViewById(R.id.map_data_panel_scrim);
        final int width = panel.getWidth();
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
        final View panel = panelView.findViewById(R.id.map_data_panel);
        final View scrim = panelView.findViewById(R.id.map_data_panel_scrim);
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
     * Populate the per-source metadata fields with values from
     * {@link MainActivity#nativeDataSources()}. Falls back to
     * generic strings if the engine has not been initialised yet
     * (the panel can still open from the menu before initGl
     * completes in some race scenarios — e.g. user taps the
     * menu button while the GL surface is still spinning up).
     */
    private void populate() {
        final String sources = MainActivity.nativeDataSources();
        if (sources == null || sources.equals("engine-not-ready")) {
            // Engine not ready — leave the layout's default placeholders.
            return;
        }
        // Format: "key|text\nkey|text\n…"
        String airspacesLine = null;
        String obstaclesLine = null;
        for (String line : sources.split("\\n")) {
            final int sep = line.indexOf('|');
            if (sep < 0) continue;
            final String key = line.substring(0, sep);
            final String text = line.substring(sep + 1);
            if (key.equals("airspaces")) airspacesLine = text;
            else if (key.equals("obstacles")) obstaclesLine = text;
        }
        if (airspacesLine != null) {
            setMeta(R.id.map_data_airspaces_meta, airspacesLine);
        }
        if (obstaclesLine != null) {
            setMeta(R.id.map_data_obstacles_meta, obstaclesLine);
        }
    }

    private void setMeta(int textViewId, String text) {
        final TextView v = panelView.findViewById(textViewId);
        if (v != null) v.setText(text);
    }

    private void wireDismiss() {
        panelView.findViewById(R.id.map_data_panel_close)
                .setOnClickListener(v -> hide());
        panelView.findViewById(R.id.map_data_panel_scrim)
                .setOnClickListener(v -> hide());
    }
}