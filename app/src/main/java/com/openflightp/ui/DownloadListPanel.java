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
 * Download list side-drawer. Mirrors {@link FlightPlanListPanel}
 * almost exactly so the two side-drawers feel like siblings:
 * right-anchored slide-in over a scrim, header bar, "+ New download"
 * primary button, scrollable list of saved entries. Tapping a row
 * sets it active (the engine + overlay highlight it on the map in
 * green); swiping left reveals a single 70dp Delete action — no
 * Edit, per the product decision.
 *
 * <p>The on-map highlight lives in {@link BoundingBoxOverlayView}
 * which is driven directly from {@link DownloadStore#activeDownload()}
 * by MainActivity whenever the panel reports an active change.
 */
public final class DownloadListPanel {

    public interface OnNewDownloadListener {
        void onNewDownloadRequested();
    }

    private final Activity activity;
    private final ViewGroup root;
    private final MainActivity main;
    private final OnNewDownloadListener newDownloadListener;

    private View panelView;
    private boolean showing = false;

    // The row's `front` view that is currently slid open
    // (translationX < 0, revealing the 70dp Delete strip). Null
    // when no row is open. Opening one row always closes any other.
    private View openRow = null;

    public DownloadListPanel(Activity activity, ViewGroup root,
                             OnNewDownloadListener newDownloadListener) {
        this.activity = activity;
        this.root = root;
        this.main = (MainActivity) activity;
        this.newDownloadListener = newDownloadListener;
    }

    public boolean isShowing() { return showing; }

    public void show() {
        if (showing) return;
        if (panelView == null) {
            panelView = LayoutInflater.from(activity)
                    .inflate(R.layout.view_download_list, root, false);
            wireDismiss();
            wireNewDownload();
        }
        root.addView(panelView);
        panelView.setVisibility(View.VISIBLE);
        repopulate();
        final View panel  = panelView.findViewById(R.id.dl_list_panel);
        final View scrim  = panelView.findViewById(R.id.dl_list_scrim);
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
        final View panel = panelView.findViewById(R.id.dl_list_panel);
        final View scrim = panelView.findViewById(R.id.dl_list_scrim);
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

    /** Force a repopulate. Called by the bbox-drag flow on success. */
    public void refresh() {
        openRow = null;
        if (panelView != null) repopulate();
    }

    // ---- internals -------------------------------------------------------

    private void wireDismiss() {
        panelView.findViewById(R.id.dl_list_close)
                .setOnClickListener(v -> hide());
        panelView.findViewById(R.id.dl_list_scrim)
                .setOnClickListener(v -> hide());
    }

    private void wireNewDownload() {
        panelView.findViewById(R.id.dl_list_new)
                .setOnClickListener(v -> {
                    hide();
                    if (newDownloadListener != null) {
                        newDownloadListener.onNewDownloadRequested();
                    }
                });
    }

    private void repopulate() {
        if (panelView == null) return;
        final LinearLayout container =
                panelView.findViewById(R.id.dl_list_container);
        final TextView empty = panelView.findViewById(R.id.dl_list_empty);
        container.removeAllViews();

        final DownloadStore store = main.downloadStore();
        final java.util.List<DownloadStore.Download> downloads = store.downloads();
        empty.setVisibility(downloads.isEmpty() ? View.VISIBLE : View.GONE);

        for (final DownloadStore.Download d : downloads) {
            final View row = LayoutInflater.from(activity)
                    .inflate(R.layout.item_download_row, container, false);
            final TextView name = row.findViewById(R.id.dl_row_name);
            final TextView sub  = row.findViewById(R.id.dl_row_sub);
            final View stripe = row.findViewById(R.id.dl_row_stripe);
            final View front  = row.findViewById(R.id.dl_row_front);
            name.setText(d.name);
            sub.setText(formatSub(d));
            final boolean isActive = (d.id == store.activeId());
            // Active row: opaque green stripe (matches the on-map
            // highlight). Inactive: 20% alpha green (a hint of the
            // accent colour, not screaming "I'm active").
            stripe.setBackgroundColor(isActive
                    ? 0xFF00C853
                    : 0x3300C853);

            // Tap toggles active. setActive(0) is the "no active
            // download" sentinel; toggling it off clears the map
            // highlight via the OnActiveChange callback wired below.
            // If the row is currently open (action strip revealed),
            // a tap closes it instead of toggling.
            front.setOnClickListener(v -> {
                if (front.getTranslationX() != 0f) {
                    closeOpenRow();
                    return;
                }
                final int next = (store.activeId() == d.id) ? 0 : d.id;
                store.setActive(next);
                main.onActiveDownloadChanged();
                repopulate();
            });

            // Swipe-left to reveal the single 70dp Delete strip.
            // Same gesture contract as FlightPlanListPanel but the
            // reveal width is half (Delete only, no Edit).
            front.setOnTouchListener(new SwipeRowTouchListener(
                    front, activity, () -> {
                        closeOpenRow();
                        openRow = front;
                    }));

            row.findViewById(R.id.dl_row_delete).setOnClickListener(v -> {
                closeOpenRow();
                final boolean wasActive = (store.activeId() == d.id);
                store.delete(d.id);
                if (wasActive) {
                    main.onActiveDownloadChanged();
                }
                repopulate();
            });

            container.addView(row);
        }
    }

    private static String formatSub(DownloadStore.Download d) {
        // Compact geographic summary + zoom range. The product
        // decision is to keep the row at one line so the list
        // stays scannable; a tap activates, a swipe deletes.
        return String.format(java.util.Locale.US,
            "%.3f,%.3f → %.3f,%.3f · z%d–%d",
            d.minLat, d.minLon, d.maxLat, d.maxLon,
            d.zoomMin, d.zoomMax);
    }

    /**
     * Snap the currently-open row shut (if any). Cheap no-op when
     * nothing is open.
     */
    private void closeOpenRow() {
        if (openRow != null) {
            openRow.animate().translationX(0f).setDuration(160L).start();
            openRow = null;
        }
    }

    /**
     * Horizontal swipe gesture for a row's front view. Same
     * contract as {@link FlightPlanListPanel.SwipeRowTouchListener}
     * with the reveal width parameterised so the download row can
     * use 70dp (Delete only) while the flight plan row keeps 140dp
     * (Edit + Delete).
     */
    private static final class SwipeRowTouchListener implements View.OnTouchListener {
        // Width of the action strip, in pixels. 70dp matches the
        // single Delete button in item_download_row.xml.
        private static final int REVEAL_DP = 70;
        private static final float OPEN_THRESHOLD = 0.4f;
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
                    return false;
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
                        if (tx > 0f) tx = 0f;
                        if (tx < -revealPx) tx = -revealPx;
                        row.setTranslationX(tx);
                        return true;
                    }
                    return false;
                }
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL: {
                    if (!dragging) {
                        if (!decided
                            && e.getActionMasked() == MotionEvent.ACTION_UP) {
                            v.performClick();
                        }
                        return false;
                    }
                    final float tx = row.getTranslationX();
                    final float opened = -tx / revealPx; // 0..1
                    if (e.getActionMasked() == MotionEvent.ACTION_CANCEL) {
                        row.animate().translationX(startTx)
                                .setDuration(140L).start();
                        return true;
                    }
                    if (opened >= OPEN_THRESHOLD) {
                        row.animate().translationX(-revealPx)
                                .setDuration(160L).start();
                        if (onOpen != null) onOpen.run();
                    } else if (opened <= CLOSE_THRESHOLD
                               || startTx < 0f) {
                        row.animate().translationX(0f)
                                .setDuration(160L).start();
                    } else {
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
