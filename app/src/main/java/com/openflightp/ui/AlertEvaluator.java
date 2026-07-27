package com.openflightp.ui;

import java.util.ArrayList;
import java.util.List;

/**
 * Pure-Java alert evaluator. Ownship pose + thresholds + the
 * JNI quadtree query → list of in-cone obstacles classified
 * by clearance severity.
 *
 * <p>Cone shape is hard-coded to spec §1:
 * 30° half-angle, 5nm forward range. No mutation of inputs;
 * all output is a fresh {@code ArrayList}.
 *
 * <p>{@link #MainActivityProbe} is the seam the JUnit test
 * uses so this class can run on the JVM with no Android
 * runtime. The production probe is {@code MainActivity}
 * itself (static native methods).
 *
 * <p><b>Brief drift:</b> {@code evaluate} is a {@code static}
 * method here, not an instance method as the brief shows. The
 * test invokes it as {@code AlertEvaluator.evaluate(...)} and
 * is the source of truth for the call shape; the scratch
 * arrays are local to each call instead of instance fields.
 */
public final class AlertEvaluator {

    /** Production seam: any object that can answer the JNI
     *  quadtree call. Lets the unit test inject a fake. */
    public interface MainActivityProbe {
        /** Mirrors {@code MainActivity.nativeGetObstaclesInCone}. */
        int nativeGetObstaclesInCone(
            double minLat, double minLon,
            double maxLat, double maxLon,
            int[] idsOut, double[] latOut, double[] lonOut,
            double[] heightMSLOut);
    }

    /** Snapshot of the ownship at the time of evaluation. */
    public static final class OwnshipPose {
        public final double lat;          // degrees
        public final double lon;          // degrees
        public final double altitudeMSLFt;// feet
        public final double headingDeg;   // 0=N, 90=E; -1 = unknown
        public final boolean valid;
        public OwnshipPose(double lat, double lon,
                           double altitudeMSLFt, double headingDeg,
                           boolean valid) {
            this.lat = lat; this.lon = lon;
            this.altitudeMSLFt = altitudeMSLFt;
            this.headingDeg = headingDeg;
            this.valid = valid;
        }
    }

    /** Cone geometry, exposed as constants so the test (and any
     *  future UI hint) can refer to a single source of truth. */
    public static final double CONE_HALF_ANGLE_DEG = 30.0;
    public static final double CONE_RANGE_NM      = 5.0;
    public static final double CONE_RANGE_M       = CONE_RANGE_NM * 1852.0;

    /** Earth radius in metres (mean). */
    private static final double EARTH_R_M = 6371000.0;

    /** Max obstacles returned per cone query — matches
     *  ObstacleStore::kMaxVisibleObstacles on the C++ side. */
    private static final int K_MAX_VISIBLE = 512;

    public static List<Alert> evaluate(
            OwnshipPose ownship,
            AlertStore.Thresholds thresholds,
            MainActivityProbe probe,
            long timestampMs) {

        final List<Alert> out = new ArrayList<>();
        if (!ownship.valid) return out;

        // Pre-allocated scratch arrays for the JNI quadtree call.
        final int[]    idsOut    = new int[K_MAX_VISIBLE];
        final double[] latOut    = new double[K_MAX_VISIBLE];
        final double[] lonOut    = new double[K_MAX_VISIBLE];
        final double[] heightOut = new double[K_MAX_VISIBLE];

        // STEP 1: cone footprint AABB.
        // Forward edge half-angle offsets.
        final double leftBearing  = ownship.headingDeg - CONE_HALF_ANGLE_DEG;
        final double rightBearing = ownship.headingDeg + CONE_HALF_ANGLE_DEG;
        // Endpoint 5nm down the left cone edge.
        final double[] leftPt = destinationPoint(
                ownship.lat, ownship.lon, leftBearing, CONE_RANGE_M);
        final double[] rightPt = destinationPoint(
                ownship.lat, ownship.lon, rightBearing, CONE_RANGE_M);
        // Take min/max of the 3 lat/lon points (left edge, right
        // edge, ownship at origin). The cone is forward-only so
        // the ownship's lat/lon is one of the corners; the other
        // two are the cone edges at max range.
        final double minLat = Math.min(Math.min(ownship.lat, leftPt[0]),
                                       rightPt[0]);
        final double maxLat = Math.max(Math.max(ownship.lat, leftPt[0]),
                                       rightPt[0]);
        final double minLon = Math.min(Math.min(ownship.lon, leftPt[1]),
                                       rightPt[1]);
        final double maxLon = Math.max(Math.max(ownship.lon, leftPt[1]),
                                       rightPt[1]);

        // STEP 2: quadtree query.
        final int n = probe.nativeGetObstaclesInCone(
                minLat, minLon, maxLat, maxLon,
                idsOut, latOut, lonOut, heightOut);
        if (n <= 0) return out;

        // STEP 3+4: precise cone filter + clearance classification.
        for (int i = 0; i < n; ++i) {
            final double dM = haversineDistance(
                    ownship.lat, ownship.lon, latOut[i], lonOut[i]);
            if (dM > CONE_RANGE_M) continue;
            final double bearing = haversineBearing(
                    ownship.lat, ownship.lon, latOut[i], lonOut[i]);
            final double offset = wrap180(bearing - ownship.headingDeg);
            if (Math.abs(offset) > CONE_HALF_ANGLE_DEG) continue;
            final double clearanceFt = ownship.altitudeMSLFt - heightOut[i];
            final Alert.Severity sev;
            if (clearanceFt < thresholds.redFt) {
                sev = Alert.Severity.RED;
            } else if (clearanceFt < thresholds.yellowFt) {
                sev = Alert.Severity.YELLOW;
            } else {
                continue;
            }
            out.add(new Alert(
                    idsOut[i],
                    typeFromBit(idsOut[i]), // see typeFromBit() below
                    dM,
                    offset,                 // signed offset from heading
                    clearanceFt,
                    sev,
                    timestampMs));
        }
        // Spec §6.2: stack newest/closest at top. The JNI quadtree
        // returns hits in Morton/Z-order, not distance order, so sort
        // the survivors by distance ascending — card index 0 in
        // AlertStackView then binds to the closest in-cone obstacle.
        // Collections.sort on ArrayList is stable, so ties preserve
        // quadtree iteration order.
        java.util.Collections.sort(out,
            (a, b) -> Double.compare(a.distanceM, b.distanceM));
        return out;
    }

    // ---- Geometry primitives ----

    /** Returns [lat, lon] of the point reached by travelling
     *  {@code distanceM} metres from (lat, lon) along the great-
     *  circle at {@code bearingDeg} (0=N, 90=E). */
    private static double[] destinationPoint(double lat, double lon,
                                              double bearingDeg,
                                              double distanceM) {
        final double phi1 = Math.toRadians(lat);
        final double lam1 = Math.toRadians(lon);
        final double theta = Math.toRadians(bearingDeg);
        final double dR    = distanceM / EARTH_R_M;
        final double phi2 = Math.asin(
                Math.sin(phi1) * Math.cos(dR)
              + Math.cos(phi1) * Math.sin(dR) * Math.cos(theta));
        final double lam2 = lam1 + Math.atan2(
                Math.sin(theta) * Math.sin(dR) * Math.cos(phi1),
                Math.cos(dR) - Math.sin(phi1) * Math.sin(phi2));
        return new double[] {
                Math.toDegrees(phi2),
                Math.toDegrees(lam2)
        };
    }

    /** Great-circle distance, metres. Vincenty's avoided — for
     *  sub-10km we don't need the precision, and a plain haversine
     *  is faster + simpler + good to ~0.5%. */
    private static double haversineDistance(
            double lat1, double lon1,
            double lat2, double lon2) {
        final double phi1 = Math.toRadians(lat1);
        final double phi2 = Math.toRadians(lat2);
        final double dPhi = Math.toRadians(lat2 - lat1);
        final double dLam = Math.toRadians(lon2 - lon1);
        final double a = Math.sin(dPhi / 2) * Math.sin(dPhi / 2)
                + Math.cos(phi1) * Math.cos(phi2)
                * Math.sin(dLam / 2) * Math.sin(dLam / 2);
        final double c = 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a));
        return EARTH_R_M * c;
    }

    /** Initial bearing from (lat1, lon1) to (lat2, lon2), degrees,
     *  0 = north, 90 = east. */
    private static double haversineBearing(
            double lat1, double lon1,
            double lat2, double lon2) {
        final double phi1 = Math.toRadians(lat1);
        final double phi2 = Math.toRadians(lat2);
        final double dLam = Math.toRadians(lon2 - lon1);
        final double y = Math.sin(dLam) * Math.cos(phi2);
        final double x = Math.cos(phi1) * Math.sin(phi2)
                - Math.sin(phi1) * Math.cos(phi2) * Math.cos(dLam);
        final double brng = Math.atan2(y, x);
        return wrap360(Math.toDegrees(brng));
    }

    /** Wrap to [-180, 180]. */
    private static double wrap180(double deg) {
        double v = deg;
        while (v >  180.0) v -= 360.0;
        while (v < -180.0) v += 360.0;
        return v;
    }
    /** Wrap to [0, 360). */
    private static double wrap360(double deg) {
        double v = deg % 360.0;
        if (v < 0.0) v += 360.0;
        return v;
    }

    /** Resolve the obstacle id (0..N) to the type string used
     *  in the alert card subtitle. The obstacle record carries
     *  the SACAA type string ("Tower", "Mast"), but the JNI
     *  doesn't surface it — to keep the JNI arrays narrow.
     *  For first cut, we use a simple default. The type string
     *  could be re-introduced in a later iteration as a separate
     *  JNI lookup.
     *
     *  <p>When the C++ side starts sending the type string in
     *  Task 5 (via a per-id lookup), this method will use the
     *  passed-in {@code OwnshipPose} for nothing and instead
     *  just return the cached type from the store. For now this
     *  returns "Obstacle".
     */
    private static String typeFromBit(int obstacleId) {
        // ponytail: first cut just shows "Obstacle". The real
        // type name comes in via a second JNI call (Task 7 wiring)
        // OR a parallel string array (rejected for size reasons).
        return "Obstacle";
    }
}