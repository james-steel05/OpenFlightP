package com.openflightp.ui;

import android.app.Activity;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.TextView;

import androidx.appcompat.widget.SwitchCompat;

import com.openflightp.MainActivity;
import com.openflightp.R;

/**
 * Alerts side-drawer. Mirrors the {@link KeySidePanel}
 * slide-in pattern (scrim + right-anchored panel). Hosts:
 * <ul>
 *   <li>The "Show cone" toggle (master switch).</li>
 *   <li>A stepper for the yellow-alert clearance threshold
 *       (50..1000 ft, step 50; default 500).</li>
 *   <li>A stepper for the red-alert clearance threshold
 *       (50..500 ft, step 50; default 100).</li>
 *   <li>A hint label.</li>
 * </ul>
 *
 * <p>All writes go straight to the persistent {@link
 * AlertStore}, which writes through to SharedPreferences.
 * No engine state — the eval runs on the 100 ms overlay
 * tick regardless of panel state, so the alerts / stack
 * still work when the panel is dismissed.
 */
public final class AlertsSidePanel {

    private final Activity activity;
    private final ViewGroup root;
    private final MainActivity main;

    private View   panelView;
    private boolean showing = false;

    private static final int MIN_STEP_FT  = 50;
    private static final int STEP_FT      = 50;
    private static final int MIN_YELLOW_FT = 100;
    private static final int MAX_YELLOW_FT = 1000;
    private static final int MIN_RED_FT    = 50;
    private static final int MAX_RED_FT    = 500;

    public AlertsSidePanel(Activity activity, ViewGroup root) {
        this.activity = activity;
        this.root = root;
        this.main = (MainActivity) activity;
    }

    public boolean isShowing() { return showing; }

    public void show() {
        if (showing) return;
        if (panelView == null) {
            panelView = LayoutInflater.from(activity)
                    .inflate(R.layout.view_alerts_panel, root, false);
            wireDismiss();
            wireConeToggle();
            wireSteppers();
        }
        refreshValues();
        root.addView(panelView);
        panelView.setVisibility(View.VISIBLE);
        final View panel = panelView.findViewById(R.id.alerts_panel);
        final View scrim = panelView.findViewById(R.id.alerts_panel_scrim);
        // ponytail: defensive — panel/scrim can be null on first call
        // before the parent has measured (root width 0). Without
        // this guard, the side-drawer crashes on first menu tap if
        // the user clicks faster than the activity's first layout.
        if (panel != null) {
            panel.measure(
                View.MeasureSpec.makeMeasureSpec(root.getWidth(), View.MeasureSpec.AT_MOST),
                View.MeasureSpec.makeMeasureSpec(root.getHeight(), View.MeasureSpec.AT_MOST));
            final int panelWidth = panel.getMeasuredWidth();
            panel.setTranslationX(panelWidth);
            panel.animate()
                    .translationX(0f)
                    .setDuration(220L)
                    .setInterpolator(new DecelerateInterpolator(1.5f))
                    .start();
        }
        if (scrim != null) {
            scrim.setAlpha(0f);
            scrim.animate().alpha(1f).setDuration(220L).start();
        }
        showing = true;
    }

    public void hide() {
        if (!showing || panelView == null) return;
        final View panel = panelView.findViewById(R.id.alerts_panel);
        final View scrim = panelView.findViewById(R.id.alerts_panel_scrim);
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

    private void refreshValues() {
        if (panelView == null) return;
        final AlertStore store = main.alertStore();
        if (store == null) return;
        // Cone toggle
        final View coneRow = panelView.findViewById(R.id.alerts_row_cone);
        if (coneRow != null) {
            final SwitchCompat sw = coneRow.findViewById(R.id.filter_row_switch);
            if (sw != null) sw.setChecked(store.isConeVisible());
            final TextView title = coneRow.findViewById(R.id.filter_row_title);
            if (title != null) title.setText("Show cone");
        }
        // Steppers
        final AlertStore.Thresholds t = store.thresholds();
        setStepper(R.id.alerts_row_yellow, "Yellow at", t.yellowFt,
                MIN_YELLOW_FT, MAX_YELLOW_FT, ft -> {
                    store.setYellowThresholdFt(ft);
                    refreshValues();
                });
        setStepper(R.id.alerts_row_red, "Red at", t.redFt,
                MIN_RED_FT, MAX_RED_FT, ft -> {
                    store.setRedThresholdFt(ft);
                    refreshValues();
                });
    }

    private interface OnStep {
        void apply(int newFt);
    }

    private void setStepper(int includeId, String title, int valueFt,
                            int minFt, int maxFt, OnStep sink) {
        final View row = panelView.findViewById(includeId);
        if (row == null) return;
        // ponytail: defensive — null guards on every findViewById
        // result so a missing include child (e.g. layout inflation
        // weirdness on certain OEM ROMs) crashes the panel rather
        // than the app.
        final TextView titleView = row.findViewById(R.id.alert_stepper_title);
        if (titleView != null) titleView.setText(title);
        final TextView valueView = row.findViewById(R.id.alert_stepper_value);
        if (valueView != null) valueView.setText(valueFt + "ft");
        final TextView minus = row.findViewById(R.id.alert_stepper_minus);
        final TextView plus  = row.findViewById(R.id.alert_stepper_plus);
        if (minus == null || plus == null) return;
        minus.setOnClickListener(v -> {
            final int next = Math.max(minFt, valueFt - STEP_FT);
            if (next != valueFt) sink.apply(next);
        });
        plus.setOnClickListener(v -> {
            final int next = Math.min(maxFt, valueFt + STEP_FT);
            if (next != valueFt) sink.apply(next);
        });
    }

    private void wireDismiss() {
        final View close = panelView.findViewById(R.id.alerts_panel_close);
        if (close != null) close.setOnClickListener(v -> hide());
        final View scrim = panelView.findViewById(R.id.alerts_panel_scrim);
        if (scrim != null) scrim.setOnClickListener(v -> hide());
    }

    private void wireConeToggle() {
        // Toggle wired once; the listener reads from the live
        // store on each tap so any external setConeVisible()
        // (e.g. on first open) is honoured. Same pattern as the
        // Filter panel's master switch.
        final View row = panelView.findViewById(R.id.alerts_row_cone);
        if (row == null) return;
        final SwitchCompat sw = row.findViewById(R.id.filter_row_switch);
        if (sw == null) return;
        sw.setOnCheckedChangeListener((btn, checked) -> {
            main.alertStore().setConeVisible(checked);
        });
    }

    private void wireSteppers() {
        // Steppers are wired lazily by refreshValues() every
        // time the panel opens / a threshold mutates (to clamp
        // the visible range against the store's clamps).
    }
}