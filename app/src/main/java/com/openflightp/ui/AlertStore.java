package com.openflightp.ui;

import android.content.Context;
import android.content.SharedPreferences;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Source-of-truth holder for the alerts feature on the Java side.
 *
 * <p>Owns:
 * <ul>
 *   <li>The live {@code List<Alert>} (in-memory only; recomputed
 *       every 100 ms by the overlay tick).</li>
 *   <li>The dismissed-anti-flap map (id → {lat, lon, ms}). An
 *       obstacle that has been tapped-to-dismiss stays out of the
 *       list until the ownship has moved > 0.5 nm OR > 5 minutes
 *       pass. Stops the alert from firing repeatedly for the
 *       same physical obstacle while the pilot is mid-action.</li>
 *   <li>{@code Thresholds} (yellowFt, redFt) and cone visibility
 *       via {@code SharedPreferences("alerts_prefs")}. Persists
 *       across process death.</li>
 * </ul>
 *
 * <p>Anti-flap merge happens in {@link #replaceAll(List, double,
 * double, long)}. The store doesn't do the cone-math itself —
 * {@link AlertEvaluator} produces the candidate list, this class
 * merges against the dismissed set and updates internal state.
 */
public final class AlertStore {

    public static final class Thresholds {
        public final int yellowFt;
        public final int redFt;
        public Thresholds(int yellowFt, int redFt) {
            this.yellowFt = yellowFt;
            this.redFt = redFt;
        }
    }

    /** One dismissed obstacle (anti-flap). Lat/lon captured so we
     *  can re-arm once the ownship moves > 0.5 nm away. */
    private static final class Dismissed {
        final double lat, lon;
        final long   timestampMs;
        Dismissed(double lat, double lon, long ts) {
            this.lat = lat; this.lon = lon; this.timestampMs = ts;
        }
    }

    private static final String PREFS        = "alerts_prefs";
    private static final String K_CONE_VISIBLE = "cone_visible";
    private static final String K_YELLOW_FT    = "yellow_threshold_ft";
    private static final String K_RED_FT       = "red_threshold_ft";

    private static final boolean DEF_CONE_VISIBLE = false;
    private static final int     DEF_YELLOW_FT    = 500;
    private static final int     DEF_RED_FT       = 100;

    /** 0.5 nautical mile, in decimal degrees latitude. Used as
     *  re-arm distance for the anti-flap. 0.5 nm ≈ 0.00825°.
     *  Longitude re-arm is scaled by 1/cos(lat) at use time. */
    private static final double REARM_DISTANCE_LAT_DEG = 0.5 * 1852.0 / 111320.0;
    private static final long   REARM_TIMEOUT_MS        = 5L * 60L * 1000L;

    private final SharedPreferences prefs;
    private final List<Alert>       alerts    = new ArrayList<>();
    private final Map<Integer, Dismissed> dismissed = new HashMap<>();

    public AlertStore(Context ctx) {
        this.prefs = ctx.getApplicationContext()
                .getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    // ---- Settings (persisted) ----

    public boolean isConeVisible() {
        return prefs.getBoolean(K_CONE_VISIBLE, DEF_CONE_VISIBLE);
    }
    public void setConeVisible(boolean v) {
        prefs.edit().putBoolean(K_CONE_VISIBLE, v).apply();
    }
    public Thresholds thresholds() {
        return new Thresholds(
            prefs.getInt(K_YELLOW_FT, DEF_YELLOW_FT),
            prefs.getInt(K_RED_FT,    DEF_RED_FT));
    }
    public void setYellowThresholdFt(int ft) {
        // Clamp: yellow >= red + 50 (so the bands never invert).
        final int red = prefs.getInt(K_RED_FT, DEF_RED_FT);
        final int clamped = Math.max(ft, red + 50);
        prefs.edit().putInt(K_YELLOW_FT, clamped).apply();
    }
    public void setRedThresholdFt(int ft) {
        final int yellow = prefs.getInt(K_YELLOW_FT, DEF_YELLOW_FT);
        // Red must be at least 50, and below yellow.
        final int clamped = Math.max(50, Math.min(ft, yellow - 50));
        prefs.edit().putInt(K_RED_FT, clamped).apply();
    }

    // ---- Alert list + anti-flap merge ----
    //
    // replaceAll() merges a fresh candidate list against the
    // dismissed-anti-flap set. For each candidate:
    //   - if its obstacleId is in `dismissed` and the ownship has
    //     moved < 0.5nm AND < 5min have passed → drop the
    //     candidate (don't re-fire the same alert).
    //   - otherwise include it.
    // For each obstacleId no longer in the candidate list:
    //   - clear its dismissed entry (re-arm).
    //
    // ownshipLat / ownshipLon / timestampMs are the current fix
    // values from the GPS at the time of the eval. We use the
    // ownship's own latitude to scale the longitude component
    // of the re-arm distance — without 1/cos(lat) the bands
    // would be a constant 0.00825° in lon, which is much
    // narrower in metres near the equator.

    public List<Alert> alerts() {
        return Collections.unmodifiableList(alerts);
    }

    public void replaceAll(List<Alert> candidates,
                           double ownshipLat, double ownshipLon,
                           long timestampMs) {
        final double rearmLonDeg = REARM_DISTANCE_LAT_DEG
                / Math.max(Math.cos(Math.toRadians(ownshipLat)), 0.1);
        alerts.clear();
        for (Alert a : candidates) {
            final Dismissed d = dismissed.get(a.obstacleId);
            if (d != null) {
                final double dLat = Math.abs(ownshipLat - d.lat);
                final double dLon = Math.abs(ownshipLon - d.lon);
                final long   dT   = timestampMs - d.timestampMs;
                final boolean stillClose =
                    dLat < REARM_DISTANCE_LAT_DEG && dLon < rearmLonDeg;
                final boolean stillRecent = dT < REARM_TIMEOUT_MS;
                if (stillClose && stillRecent) continue; // skip; dismissed
            }
            alerts.add(a);
        }
        // Re-arm: any dismissed id that is no longer in the
        // candidate list at all has cleared its alert state;
        // drop its dismissed entry so a future alert can fire.
        final java.util.Set<Integer> seenIds = new java.util.HashSet<>();
        for (Alert a : alerts) seenIds.add(a.obstacleId);
        dismissed.keySet().retainAll(seenIds);
    }

    /** Mark alert `id` as dismissed at the current ownship position.
     *  Subsequent replaceAll() calls will skip obstacles with this id
     *  until re-arm. */
    public void dismiss(int id, double ownshipLat, double ownshipLon,
                        long timestampMs) {
        dismissed.put(id, new Dismissed(ownshipLat, ownshipLon, timestampMs));
    }

    // ---- Test seam (only AlertEvaluatorTest calls this) ----

    /** Test-only: number of currently-dismissed ids. */
    int dismissedCountForTest() { return dismissed.size(); }

    /** Test-only: directly inject an alert (used by
     *  AlertEvaluatorTest when feeding a synthetic list to
     *  replaceAll). The supplied list is the candidates; the
     *  store applies the same anti-flap merge as usual. */
    void injectCandidatesForTest(List<Alert> candidates,
                                  double ownshipLat, double ownshipLon,
                                  long timestampMs) {
        replaceAll(candidates, ownshipLat, ownshipLon, timestampMs);
    }
}