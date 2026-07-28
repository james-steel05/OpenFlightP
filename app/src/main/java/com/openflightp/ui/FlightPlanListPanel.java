package com.openflightp.ui;

import android.app.Activity;
import android.view.LayoutInflater;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.openflightp.MainActivity;
import com.openflightp.R;

/**
 * Flight plan list side-drawer. Mirrors the {@link KeySidePanel}
 * and {@link FilterSidePanel} pattern: slide-in from the right
 * over a translucent scrim, dismissed by the close button or a
 * scrim tap.
 *
 * <p>Top of the body: a single "+ New flight plan" primary button
 * that opens the editor. Below it: a vertical list of saved plans.
 * Tapping a row calls {@link FlightPlanStore#setActive} and pushes
 * the new active id down to the engine so the line + markers
 * appear on the map.
 *
 * <p>No edit flow: per the product decision, tapping only
 * activates. The user can long-press a row in a future iteration
 * to open the editor pre-populated with that plan's points; the
 * current scope is "list + activate only".
 *
 * <p>Repaint: the panel re-reads the store every time {@link #show}
 * is called, so the visible list always matches the on-disk state
 * (including any plans added by the editor flow).
 */
public final class FlightPlanListPanel {

    public interface OnNewPlanListener {
        void onNewPlanRequested();
    }

    private final Activity activity;
    private final ViewGroup root;
    private final MainActivity main;
    private final OnNewPlanListener newPlanListener;

    private View panelView;
    private boolean showing = false;

    // The row's `front` view that is currently slid open
    // (translationX < 0, revealing the action strip). Null when
    // no row is open. Opening one row always closes any other.
    private View openRow = null;

    public FlightPlanListPanel(Activity activity, ViewGroup root,
                               OnNewPlanListener newPlanListener) {
        this.activity = activity;
        this.root = root;
        this.main = (MainActivity) activity;
        this.newPlanListener = newPlanListener;
    }

    public boolean isShowing() { return showing; }

    public void show() {
        if (showing) return;
        if (panelView == null) {
            panelView = LayoutInflater.from(activity)
                    .inflate(R.layout.view_flight_plan_list, root, false);
            wireDismiss();
            wireNewPlan();
        }
        root.addView(panelView);
        panelView.setVisibility(View.VISIBLE);
        repopulate();
        final View panel  = panelView.findViewById(R.id.fp_list_panel);
        final View scrim  = panelView.findViewById(R.id.fp_list_scrim);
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
        scrim.animate().alpha(1f).setDuration(220L).start();
        showing = true;
    }

    public void hide() {
        if (!showing || panelView == null) return;
        final View panel = panelView.findViewById(R.id.fp_list_panel);
        final View scrim = panelView.findViewById(R.id.fp_list_scrim);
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

    /**
     * Force a repopulate. Called by the editor flow when it returns
     * to the list with a new / changed / deleted plan.
     */
    public void refresh() {
        // The view refs in openRow become stale after repopulate().
        openRow = null;
        if (panelView != null) repopulate();
    }

    // ---- internals -------------------------------------------------------

    private void wireDismiss() {
        panelView.findViewById(R.id.fp_list_close)
                .setOnClickListener(v -> hide());
        panelView.findViewById(R.id.fp_list_scrim)
                .setOnClickListener(v -> hide());
    }

    private void wireNewPlan() {
        panelView.findViewById(R.id.fp_list_new)
                .setOnClickListener(v -> {
                    hide();
                    if (newPlanListener != null) {
                        newPlanListener.onNewPlanRequested();
                    }
                });
    }

    private void repopulate() {
        if (panelView == null) return;
        final LinearLayout container =
                panelView.findViewById(R.id.fp_list_container);
        final TextView empty = panelView.findViewById(R.id.fp_list_empty);
        container.removeAllViews();

        final FlightPlanStore store = main.flightPlanStore();
        final java.util.List<FlightPlanStore.Plan> plans = store.plans();
        empty.setVisibility(plans.isEmpty() ? View.VISIBLE : View.GONE);

        for (final FlightPlanStore.Plan p : plans) {
            final View row = LayoutInflater.from(activity)
                    .inflate(R.layout.item_flight_plan_row, container, false);
            final TextView name = row.findViewById(R.id.fp_row_name);
            final TextView sub  = row.findViewById(R.id.fp_row_sub);
            final View stripe = row.findViewById(R.id.fp_row_stripe);
            final View front  = row.findViewById(R.id.fp_row_front);
            name.setText(p.name);
            sub.setText(p.pointCount() + " point" + (p.pointCount() == 1 ? "" : "s"));
            final boolean isActive = (p.id == store.activeId());
            stripe.setBackgroundColor(isActive
                    ? 0xFFFF33BB
                    : 0x33FF33BB);

            // Tap-active-row-again to deselect: setActive(0) is the
            // "no active plan" sentinel in FlightPlanStore. If the
            // row is currently open (showing the action strip), a
            // tap closes it instead of toggling active.
            front.setOnClickListener(v -> {
                if (front.getTranslationX() != 0f) {
                    closeOpenRow();
                    return;
                }
                final int next = (store.activeId() == p.id) ? 0 : p.id;
                store.setActive(next);
                store.pushActiveToNative(main);
                repopulate();
            });

            // Swipe-left to reveal the Edit/Delete strip. A short
            // right-swipe or a tap elsewhere closes it. See
            // SwipeRowTouchListener for the gesture contract. The
            // onOpen hook records this row as the panel's open row
            // after closing any previous one.
            front.setOnTouchListener(new SwipeRowTouchListener(
                    front, activity, () -> {
                        closeOpenRow();
                        openRow = front;
                    }));

            // Edit opens the existing editor flow. The editor
            // already populates from the store by id; saving
            // overwrites the same entry.
            row.findViewById(R.id.fp_row_edit).setOnClickListener(v -> {
                closeOpenRow();
                hide();
                main.showFlightPlanEditor(p.id);
            });

            // Delete removes the plan. If it was active, the
            // store also clears activeId (see FlightPlanStore.delete)
            // and the renderer early-outs on null active plan.
            row.findViewById(R.id.fp_row_delete).setOnClickListener(v -> {
                closeOpenRow();
                store.delete(p.id);
                store.pushActiveToNative(main);
                repopulate();
            });

            container.addView(row);
        }
    }

    /**
     * Snap the currently-open row shut (if any). Cheap no-op when
     * nothing is open. Called when a different row opens or when
     * the list re-populates.
     */
    private void closeOpenRow() {
        if (openRow != null) {
            openRow.animate().translationX(0f).setDuration(160L).start();
            openRow = null;
        }
    }

    /**
     * Horizontal swipe gesture for a row's front view.
     *
     * <p>Contract:
     * <ul>
     *   <li>Swiping left (negative dx) opens the row — the front
     *       translates to -kRevealWidth, revealing the action strip
     *       painted behind it.</li>
     *   <li>Swiping right past the snap threshold closes it back to
     *       translationX = 0.</li>
     *   <li>A tap (movement below slop) is forwarded to the row's
     *       own OnClickListener via {@code performClick()}.</li>
     *   <li>On opening, calls the supplied onOpen hook so the panel
     *       can close any previously-open row.</li>
     * </ul>
     *
     * <p>Only horizontal motion is consumed; vertical scrolls
     * (the list is in a ScrollView) bubble up untouched because
     * the touch is only captured once |dx| > |dy| past slop.
     */
    private static final class SwipeRowTouchListener implements View.OnTouchListener {
        // Width of the action strip, in pixels. Computed once from
        // the row's measure; the buttons are 140dp so this matches
        // item_flight_plan_row.xml.
        private static final int REVEAL_DP = 140;
        // Snap-open once the user has dragged past this fraction
        // of the reveal width.
        private static final float OPEN_THRESHOLD = 0.4f;
        // Snap-closed if the user releases with translationX below
        // this fraction (helps a "barely open" row snap shut).
        private static final float CLOSE_THRESHOLD = 0.2f;

        private final View row;
        private final int slop;
        private final int revealPx;
        private final Runnable onOpen;

        private float downX = 0f, downY = 0f;
        private float startTx = 0f;
        private boolean dragging = false;
        private boolean decided = false;

        SwipeRowTouchListener(View row, Activity activity, Runnable onOpen) {
            this.row = row;
            this.slop = ViewConfiguration.get(activity).getScaledTouchSlop();
            this.revealPx = (int) (REVEAL_DP * activity.getResources()
                    .getDisplayMetrics().density);
            this.onOpen = onOpen;
        }

        @Override
        public boolean onTouch(View v, MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: {
                    downX = e.getRawX();
                    downY = e.getRawY();
                    startTx = row.getTranslationX();
                    dragging = false;
                    decided = false;
                    return false; // don't consume until we know it's a swipe
                }
                case MotionEvent.ACTION_MOVE: {
                    final float dx = e.getRawX() - downX;
                    final float dy = e.getRawY() - downY;
                    if (!decided) {
                        if (Math.abs(dx) > slop || Math.abs(dy) > slop) {
                            // Vertical scroll wins if the user is
                            // scrolling the list; only commit to a
                            // swipe if horizontal dominates.
                            if (Math.abs(dx) > Math.abs(dy)) {
                                dragging = true;
                            }
                            decided = true;
                        }
                    }
                    if (dragging) {
                        float tx = startTx + dx;
                        // Clamp: don't allow dragging right past
                        // closed, and don't drag left past the
                        // action strip width.
                        if (tx > 0f) tx = 0f;
                        if (tx < -revealPx) tx = -revealPx;
                        row.setTranslationX(tx);
                        return true; // consume the swipe
                    }
                    return false;
                }
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL: {
                    if (!dragging) {
                        // Treated as a tap — but only if we never
                        // committed to any direction. A pure tap
                        // (decided == false) forwards to click; a
                        // vertical scroll (decided == true, !dragging)
                        // must NOT trigger a click on the row the
                        // user was scrolling past.
                        if (!decided
                            && e.getActionMasked() == MotionEvent.ACTION_UP) {
                            v.performClick();
                        }
                        return false;
                    }
                    final float tx = row.getTranslationX();
                    final float opened = -tx / revealPx; // 0..1
                    if (e.getActionMasked() == MotionEvent.ACTION_CANCEL) {
                        // Snap back to where we started.
                        row.animate().translationX(startTx)
                                .setDuration(140L).start();
                        return true;
                    }
                    if (opened >= OPEN_THRESHOLD) {
                        // Snap fully open and notify the panel so
                        // it can close any previously-open row.
                        row.animate().translationX(-revealPx)
                                .setDuration(160L).start();
                        if (onOpen != null) onOpen.run();
                    } else if (opened <= CLOSE_THRESHOLD
                               || startTx < 0f) {
                        // Snap shut. The startTx<0 branch handles
                        // a swipe-to-close gesture on an open row.
                        row.animate().translationX(0f)
                                .setDuration(160L).start();
                    } else {
                        // Mid-zone, was-closed: stay closed.
                        row.animate().translationX(0f)
                                .setDuration(160L).start();
                    }
                    return true;
                }
            }
            return false;
        }
    }
}
