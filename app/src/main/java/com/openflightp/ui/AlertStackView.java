package com.openflightp.ui;

import android.content.Context;
import android.util.AttributeSet;
import android.view.LayoutInflater;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.openflightp.MainActivity;

import java.util.List;
import java.util.Locale;

/**
 * Bottom-right stack of in-cone alerts. Inflates one
 * {@code view_alert_card} per {@link com.openflightp.ui.Alert}
 * (capped at 5), coloured by severity. Tap-to-dismiss routes
 * to {@link AlertStore#dismiss} so the anti-flap merge in
 * {@code replaceAll} will hold the same id back next tick.
 *
 * <p>Rendering is allocation-free on the hot path:
 * we keep an internal list of card views and re-bind text /
 * colours in place; new cards are inflated lazily, old ones are
 * hidden (not removed) so a re-show doesn't pay the inflate cost
 * again.
 */
public final class AlertStackView extends LinearLayout {

    /** Max cards visible at once. The spec calls for "a stack";
     *  five keeps the bottom-right zone from crowding out the
     *  flight plan / navaid card slots. */
    private static final int MAX_CARDS = 5;

    private final java.util.List<View> cards = new java.util.ArrayList<>();

    public AlertStackView(Context ctx) {
        super(ctx);
        setOrientation(VERTICAL);
    }
    public AlertStackView(Context ctx, AttributeSet attrs) {
        super(ctx, attrs);
        setOrientation(VERTICAL);
    }
    public AlertStackView(Context ctx, AttributeSet attrs, int d) {
        super(ctx, attrs, d);
        setOrientation(VERTICAL);
    }

    /** Update the stack to reflect `alerts`. Reuses existing
     *  inflated cards when possible. */
    public void setAlerts(List<Alert> alerts) {
        if (alerts == null) alerts = java.util.Collections.emptyList();
        final int want = Math.min(alerts.size(), MAX_CARDS);
        // Grow card pool if needed.
        while (cards.size() < want) {
            final View card = LayoutInflater.from(getContext())
                    .inflate(com.openflightp.R.layout.view_alert_card, this, false);
            addView(card);
            cards.add(card);
        }
        // Bind / hide.
        for (int i = 0; i < cards.size(); ++i) {
            final View card = cards.get(i);
            if (i < want) {
                bindCard(card, alerts.get(i));
                card.setVisibility(VISIBLE);
                // Spec §6.2: "Up to 5 visible; older ones fade out
                // at 70% alpha." The newest (i == 0, drawn at the
                // top of the vertical stack) stays full-alpha; all
                // subsequent cards — newer → older — fade to 0.7.
                card.setAlpha(i == 0 ? 1.0f : 0.7f);
            } else {
                card.setVisibility(GONE);
            }
        }
    }

    private void bindCard(View card, final Alert a) {
        final TextView stripe = card.findViewById(
                com.openflightp.R.id.alert_card_stripe);
        final TextView icon   = card.findViewById(
                com.openflightp.R.id.alert_card_icon);
        final int colour = (a.severity == Alert.Severity.RED)
                ? 0xFFD32F2F
                : 0xFFFFC107;
        stripe.setBackgroundColor(colour);
        icon.setTextColor(colour);
        ((TextView) card.findViewById(com.openflightp.R.id.alert_card_type))
                .setText(a.type);
        final String distLabel = (a.distanceM < 1000.0)
                ? String.format(Locale.US, "%dm", (int) a.distanceM)
                : String.format(Locale.US, "%.1fnm",
                        a.distanceM / 1852.0);
        ((TextView) card.findViewById(
                com.openflightp.R.id.alert_card_distance)).setText(distLabel);
        ((TextView) card.findViewById(
                com.openflightp.R.id.alert_card_bearing))
                .setText(bearingArrow(a.bearingDeg));
        // We don't have obstacle.heightAGL on the wire (only
        // heightMSL). For first cut the subtitle shows the
        // clearance directly; heightAGL can be added in Task 11
        // by extending the JNI array or by exposing a per-id
        // lookup. Until then the subtitle is "clearance Xft".
        ((TextView) card.findViewById(
                com.openflightp.R.id.alert_card_subtitle))
                .setText(String.format(Locale.US,
                        "clearance %.0fft", a.clearanceFt));

        card.setOnClickListener(v -> {
            final MainActivity main = MainActivity.instance();
            if (main != null) {
                final OwnshipStateLite pose = main.lastOwnshipPose();
                if (pose != null && main.alertStore() != null) {
                    main.alertStore().dismiss(
                            a.obstacleId,
                            pose.lat, pose.lon,
                            System.currentTimeMillis());
                    // Re-evaluate immediately so the dismissed
                    // card disappears.
                    main.tickAlerts();
                }
            }
        });
    }

    /** Returns a 16-direction arrow (↑, ↗, →, …, ↖) for the
     *  given signed bearing offset from the ownship heading.
     *  bearing = 0 → ↑; bearing > 0 turns right (clockwise). */
    private static String bearingArrow(double bearingDeg) {
        // 16 sectors; 22.5° each.
        final int idx = (int) Math.round(wrap(bearingDeg) / 22.5) % 16;
        final String[] arrows = {
            "↑",  "↗", "↗", "→",
            "→",  "↘", "↘", "↓",
            "↓",  "↙", "↙", "←",
            "←",  "↖", "↖", "↑"
        };
        return arrows[((idx % 16) + 16) % 16];
    }
    private static double wrap(double deg) {
        double v = deg % 360.0;
        if (v < 0.0) v += 360.0;
        return v;
    }

    /** Tiny immutable snapshot of the last ownship pose read by
     *  MainActivity, used by the dismiss handler. Held by the
     *  activity, recreated on each tickAlerts() call. Not
     *  part of the public spec API — used only by this view. */
    public static final class OwnshipStateLite {
        public final double lat, lon, altitudeMSLFt;
        public final double headingDeg;
        public final long   timestampMs;
        public OwnshipStateLite(double lat, double lon,
                                double altitudeMSLFt,
                                double headingDeg, long ts) {
            this.lat = lat; this.lon = lon;
            this.altitudeMSLFt = altitudeMSLFt;
            this.headingDeg = headingDeg;
            this.timestampMs = ts;
        }
    }
}
