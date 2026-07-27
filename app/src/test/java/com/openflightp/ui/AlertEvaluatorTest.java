package com.openflightp.ui;

import org.junit.Before;
import org.junit.Test;

import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

/**
 * Unit tests for the alert evaluation math. Ownship pose +
 * thresholds + cone shape → List<Alert>. The JNI bridge is
 * replaced with a hand-rolled {@link FakeMainActivity} so the
 * test runs without an Android runtime.
 *
 * <p>The pure-Java cone math (haversine + bearing) is
 * the only thing we don't already exercise end-to-end via
 * the C++ side, so the test targets that path.
 *
 * <p><b>Deviation notes vs. the brief:</b>
 * <ul>
 *   <li>{@code Alert.Severity} is referenced as
 *       {@code com.openflightp.ui.Alert.Severity}, not
 *       {@code AlertStore.Alert.Severity} — the brief's Task 1
 *       interface sketch described {@code Alert} as a nested
 *       class of {@code AlertStore}, but the shipped Task 1
 *       implementation placed {@code Alert} as a top-level class
 *       in {@code com.openflightp.ui}. Task 1's own report
 *       documents this; the test aligns with reality.</li>
 *   <li>{@code new android.content.ContextWrapper(null)} from
 *       the brief is replaced with a tiny {@link FakeContext}
 *       inner class. {@code ContextWrapper(null)} is unusable
 *       in a JVM unit test: with the default Android mock JAR
 *       the body throws, and with {@code returnDefaultValues}
 *       the null-deref still propagates before the constructor
 *       can return. The {@link FakeContext} self-references
 *       from {@code getApplicationContext()} so the
 *       {@code AlertStore} ctor completes without touching the
 *       Android framework.</li>
 * </ul>
 */
public class AlertEvaluatorTest {

    private FakeMainActivity fake;

    @Before public void setUp() {
        fake = new FakeMainActivity();
    }

    @Test public void obstacleDirectlyAhead_clearanceRed_returnsRedAlert() {
        // Ownship at JNB airfield (26.13 S, 28.24 E), 6000 ft MSL.
        // Obstacle 1 nm due north, height 5950 ft → 50 ft clearance → RED.
        // 1 nm north = 1852 m / 111320 m/° ≈ 0.01664°, so lat = -26.1333 + 0.01664
        // ≈ -26.11665 (the brief's -25.56665 was a 1° typo and lands the
        // obstacle 34 nm north, outside the 5 nm cone).
        fake.addObstacle(0, -26.11665, 28.24, 5950.0, "Tower");
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6000.0, 0.0, true),
            new AlertStore.Thresholds(500, 100),
            fake,
            /* timestampMs */ 1000L);
        assertEquals(1, alerts.size());
        assertEquals(Alert.Severity.RED,
                     alerts.get(0).severity);
    }

    @Test public void obstacleDirectlyAhead_clearanceYellow_returnsYellow() {
        // Same as above but ownship at 6200 ft → 250 ft clearance → YELLOW.
        fake.addObstacle(0, -26.11665, 28.24, 5950.0, "Tower");
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6200.0, 0.0, true),
            new AlertStore.Thresholds(500, 100),
            fake, 1000L);
        assertEquals(1, alerts.size());
        assertEquals(Alert.Severity.YELLOW,
                     alerts.get(0).severity);
    }

    @Test public void obstacleAhead_clearanceAboveYellow_notInList() {
        // 6200 ft ownship, 5950 ft obstacle → 250 ft clearance. Per the
        // Alert.Severity contract, "clearance ABOVE the yellow threshold
        // means not an alert". With yellow=200, 250 > 200 → not in list.
        // (Brief's threshold of 1500 had the wrong semantic — 250 ft
        // clearance is BELOW a 1500 ft yellow threshold, which is a
        // YELLOW alert by spec, so the brief's test setup contradicted
        // the test name.)
        fake.addObstacle(0, -26.11665, 28.24, 5950.0, "Tower");
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6200.0, 0.0, true),
            new AlertStore.Thresholds(200, 100),
            fake, 1000L);
        assertTrue(alerts.isEmpty());
    }

    @Test public void obstacleBehind_neverAlert() {
        // Ownship heading 0 (north). Obstacle is south, 1 nm away.
        // 1 nm south = -26.1333 - 0.01664 ≈ -26.14994 (the brief's -26.7167
        // was a 1° typo and lands the obstacle 35 nm south — still outside
        // the cone so the test still passes either way; corrected for
        // faithfulness to the "1 nm south" comment).
        fake.addObstacle(0, -26.14994, 28.24, 5950.0, "Tower");
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6000.0, 0.0, true),
            new AlertStore.Thresholds(500, 100),
            fake, 1000L);
        assertTrue(alerts.isEmpty());
    }

    @Test public void obstacleAt45DegreesOffAxis_neverAlert() {
        // Bearing 045° from ownship (i.e. NE). 1 nm distance.
        // 1 nm = 1852 m, lat component = 1852 * cos(45°)/111320 ≈ 0.01176°
        // Ownship 26.1333 S, 28.24 E. Obstacle = (26.1333 - 0.01176, 28.24 + 0.01176).
        fake.addObstacle(0, -26.1333 + 0.01176, 28.24 + 0.01176,
                         5950.0, "Tower");
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6000.0, 0.0, true),
            new AlertStore.Thresholds(500, 100),
            fake, 1000L);
        assertTrue(alerts.isEmpty());
    }

    @Test public void obstacleBeyond5nm_neverAlert() {
        // 10 nm ahead, clearance extreme — out of cone range, not
        // a member of the result list.
        // 10 nm north of (26.1333 S, 28.24 E) = 10 * 1852 / 111320 ≈ 0.16636°
        // north, so obstacle lat = -26.1333 + 0.16636.
        fake.addObstacle(0, -26.1333 + 0.16636, 28.24, 5950.0, "Tower");
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6000.0, 0.0, true),
            new AlertStore.Thresholds(500, 100),
            fake, 1000L);
        assertTrue(alerts.isEmpty());
    }

    @Test public void outputIsSortedByDistanceAscending() {
        // Three in-cone obstacles added out of distance order.
        // The JNI fake returns them in insertion order (Morton-like),
        // so the evaluator must explicitly sort the survivors before
        // returning — otherwise the stack would render the quadtree's
        // iteration order, not the user's "closest first" expectation.
        fake.addObstacle(0, -26.11665, 28.24, 5950.0, "Far");    // ~1 nm
        fake.addObstacle(1, -26.12800, 28.24, 5950.0, "Nearest"); // ~0.3 nm
        fake.addObstacle(2, -26.12200, 28.24, 5950.0, "Mid");    // ~0.6 nm
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6000.0, 0.0, true),
            new AlertStore.Thresholds(500, 100),
            fake, 1000L);
        assertEquals(3, alerts.size());
        assertTrue("nearest should be first: got " + alerts.get(0).distanceM
                   + " then " + alerts.get(1).distanceM,
                   alerts.get(0).distanceM < alerts.get(1).distanceM);
        assertTrue("mid should be second",
                   alerts.get(1).distanceM < alerts.get(2).distanceM);
        assertTrue(alerts.get(0).distanceM < 1000.0);  // ~590 m < 1 nm
    }

    @Test public void obstacleDirectlyAhead_negativeClearance_returnsRed() {
        // Ownship below obstacle top — clearance = -50 ft. No
        // clearance > 0 gate; first branch (clearance < redFt) fires.
        fake.addObstacle(0, -26.11665, 28.24, 6000.0, "Tower");
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 5950.0, 0.0, true),
            new AlertStore.Thresholds(500, 100),
            fake, 1000L);
        assertEquals(1, alerts.size());
        assertEquals(Alert.Severity.RED,
                     alerts.get(0).severity);
        assertEquals(-50.0, alerts.get(0).clearanceFt, 0.001);
    }

    @Test public void heightIsObstacleTop_notGroundElevation() {
        // The wire's height field must be the obstacle top, not the
        // ground elevation. Ownship at 6000 ft, obstacle top at 6100 ft
        // → clearance = -100 ft → RED. (Regression for the bug where
        // Engine.cpp:950 used rec.elevM (ground elev) instead of
        // rec.elevM + rec.heightM, which would have inflated the
        // clearance by the ground elevation in feet.)
        fake.addObstacle(0, -26.11665, 28.24, 6100.0, "Tower"); // top
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6000.0, 0.0, true),
            new AlertStore.Thresholds(500, 100),
            fake, 1000L);
        assertEquals(1, alerts.size());
        assertEquals(-100.0, alerts.get(0).clearanceFt, 0.001);
        assertEquals(Alert.Severity.RED,
                     alerts.get(0).severity);
    }

    @Test public void invalidOwnship_noAlerts() {
        // Ownship.valid = false → no eval, no alerts.
        fake.addObstacle(0, -25.56665, 28.24, 5950.0, "Tower");
        List<Alert> alerts = AlertEvaluator.evaluate(
            new AlertEvaluator.OwnshipPose(
                -26.1333, 28.24, 6000.0, 0.0, /* valid */ false),
            new AlertStore.Thresholds(500, 100),
            fake, 1000L);
        assertTrue(alerts.isEmpty());
    }

    @Test public void antiFlap_dismissedObstacleSkipped_thenReArmsAfterDistance() {
        AlertStore store = new AlertStore(new FakeContext());
        fake.addObstacle(0, -26.11665, 28.24, 5950.0, "Tower");
        // First tick: alert fires (50 ft clearance → RED).
        List<Alert> first =
            AlertEvaluator.evaluate(
                new AlertEvaluator.OwnshipPose(
                    -26.1333, 28.24, 6000.0, 0.0, true),
                new AlertStore.Thresholds(500, 100),
                fake, 1000L);
        store.replaceAll(first, -26.1333, 28.24, 1000L);
        assertEquals(1, store.alerts().size());
        // User dismisses.
        store.dismiss(0, -26.1333, 28.24, 1000L);
        assertEquals(1, store.dismissedCountForTest());
        // Second tick, ownship hasn't moved. The same alert should
        // NOT fire.
        List<Alert> second =
            AlertEvaluator.evaluate(
                new AlertEvaluator.OwnshipPose(
                    -26.1333, 28.24, 6000.0, 0.0, true),
                new AlertStore.Thresholds(500, 100),
                fake, 2000L);
        store.replaceAll(second, -26.1333, 28.24, 2000L);
        assertEquals(0, store.alerts().size());
        // Third tick, ownship has moved > 0.5 nm but is still inside
        // the 5 nm cone (2 nm south of the obstacle). Re-arm fires.
        // (Brief's -25.0 was a typo: at 1° lat = 60 nm the obstacle
        // is ~67 nm away and outside the 5 nm cone — no candidate
        // alert could fire. Moved to -26.15 so the obstacle is in
        // cone and the re-arm path actually exercises.)
        List<Alert> third =
            AlertEvaluator.evaluate(
                new AlertEvaluator.OwnshipPose(
                    -26.15, 28.24, 6000.0, 0.0, true),
                new AlertStore.Thresholds(500, 100),
                fake, 3000L);
        store.replaceAll(third, -26.15, 28.24, 3000L);
        assertEquals(1, store.alerts().size());
    }

    /** Minimal Context stand-in for the AlertStore constructor.
     *  Self-references from getApplicationContext() and returns a
     *  no-op SharedPreferences from getSharedPreferences() so the
     *  ctor completes without ever touching the Android framework. */
    private static final class FakeContext
            extends android.content.ContextWrapper {
        FakeContext() { super(null); }
        @Override public android.content.Context getApplicationContext() {
            return this;
        }
        @Override public android.content.SharedPreferences
                getSharedPreferences(String name, int mode) {
            return new FakeSharedPreferences();
        }
    }

    /** No-op SharedPreferences; {@link #edit()} returns a no-op
     *  Editor. The chain edit().putX().apply() resolves because
     *  every Editor method returns the same Editor instance. */
    private static final class FakeSharedPreferences
            implements android.content.SharedPreferences {
        private final android.content.SharedPreferences.Editor editor =
                new FakeEditor();
        @Override public android.content.SharedPreferences.Editor
                edit() { return editor; }
        @Override public boolean contains(String k) { return false; }
        @Override public java.util.Map<String, ?> getAll() {
            return java.util.Collections.emptyMap();
        }
        @Override public boolean getBoolean(String k, boolean d) { return d; }
        @Override public float getFloat(String k, float d) { return d; }
        @Override public int getInt(String k, int d) { return d; }
        @Override public long getLong(String k, long d) { return d; }
        @Override public String getString(String k, String d) { return d; }
        @Override public java.util.Set<String> getStringSet(
                String k, java.util.Set<String> d) { return d; }
        @Override public void registerOnSharedPreferenceChangeListener(
                android.content.SharedPreferences.OnSharedPreferenceChangeListener l) {}
        @Override public void unregisterOnSharedPreferenceChangeListener(
                android.content.SharedPreferences.OnSharedPreferenceChangeListener l) {}
    }

    /** No-op Editor; all putX() and remove()/clear() return {@code
     *  this} so the chain edit().putX().apply() compiles and runs. */
    private static final class FakeEditor
            implements android.content.SharedPreferences.Editor {
        @Override public android.content.SharedPreferences.Editor
                putBoolean(String k, boolean v) { return this; }
        @Override public android.content.SharedPreferences.Editor
                putFloat(String k, float v) { return this; }
        @Override public android.content.SharedPreferences.Editor
                putInt(String k, int v) { return this; }
        @Override public android.content.SharedPreferences.Editor
                putLong(String k, long v) { return this; }
        @Override public android.content.SharedPreferences.Editor
                putString(String k, String v) { return this; }
        @Override public android.content.SharedPreferences.Editor
                putStringSet(String k, java.util.Set<String> v) { return this; }
        @Override public android.content.SharedPreferences.Editor
                remove(String k) { return this; }
        @Override public android.content.SharedPreferences.Editor
                clear() { return this; }
        @Override public boolean commit() { return true; }
        @Override public void apply() {}
    }

    /** Minimal MainActivity stand-in for the JNI surface. Holds a
     *  scripted obstacle list; when AlertEvaluator asks for the
     *  cone query it filters its own list against the requested
     *  AABB (mirroring the C++ Quadtree behaviour). */
    static final class FakeMainActivity
            implements AlertEvaluator.MainActivityProbe {
        private final List<int[]> ids = new ArrayList<>();
        private final List<double[]> lats = new ArrayList<>();
        private final List<double[]> lons = new ArrayList<>();
        private final List<double[]> heights = new ArrayList<>();
        private final List<String> types = new ArrayList<>();

        void addObstacle(int id, double lat, double lon,
                         double heightMSLFt, String type) {
            ids.add(new int[]{id});
            lats.add(new double[]{lat});
            lons.add(new double[]{lon});
            heights.add(new double[]{heightMSLFt});
            types.add(type);
        }

        @Override public int nativeGetObstaclesInCone(
                double minLat, double minLon,
                double maxLat, double maxLon,
                int[] idsOut, double[] latOut, double[] lonOut,
                double[] heightMSLOut) {
            int w = 0;
            for (int i = 0; i < ids.size(); ++i) {
                final double lat = lats.get(i)[0];
                final double lon = lons.get(i)[0];
                if (lat < minLat || lat > maxLat) continue;
                if (lon < minLon || lon > maxLon) continue;
                idsOut[w] = ids.get(i)[0];
                latOut[w] = lat;
                lonOut[w] = lon;
                heightMSLOut[w] = heights.get(i)[0];
                ++w;
            }
            return w;
        }
    }
}