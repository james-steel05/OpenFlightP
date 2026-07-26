package com.openflightp.ui;

/**
 * Immutable record for one in-cone obstacle at the moment its
 * severity was classified. Held by {@link AlertStore}; created
 * by {@link AlertEvaluator}.
 *
 * <p>Field units are explicit so the evaluator / store / view
 * can each read the type without an inline comment every call
 * site:
 * <ul>
 *   <li>{@code distanceM}  — haversine metres from ownship.</li>
 *   <li>{@code bearingDeg} — 0..360, 0 = ownship heading
 *       direction (positive clockwise from the aircraft nose).</li>
 *   <li>{@code clearanceFt} — ownship altitude MSL minus
 *       obstacle height MSL, in feet. Negative when the ownship
 *       is below the obstacle top.</li>
 *   <li>{@code severity}    — RED or YELLOW. No GREEN; clearance
 *       above the yellow threshold means "not an alert" and the
 *       obstacle does not appear in the list at all.</li>
 * </ul>
 */
public final class Alert {

    public enum Severity { RED, YELLOW }

    public final int       obstacleId;
    public final String   type;
    public final double   distanceM;
    public final double   bearingDeg;
    public final double   clearanceFt;
    public final Severity severity;
    public final long     timestampMs;

    public Alert(int obstacleId, String type,
                 double distanceM, double bearingDeg,
                 double clearanceFt, Severity severity,
                 long timestampMs) {
        this.obstacleId = obstacleId;
        this.type = type;
        this.distanceM = distanceM;
        this.bearingDeg = bearingDeg;
        this.clearanceFt = clearanceFt;
        this.severity = severity;
        this.timestampMs = timestampMs;
    }
}