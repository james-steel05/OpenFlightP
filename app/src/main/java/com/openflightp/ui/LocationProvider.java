// LocationProvider.java — Step 12 / Task 8
//
// Wraps Android LocationManager + SensorManager to feed ownship
// position/heading into the engine. Updates the engine via the
// OnOwnshipListener callback (called on the main thread).
//
// Heading source selection:
//   - GPS course (loc.getBearing()) when speed >= 2.0 m/s.
//   - Compass (TYPE_ROTATION_VECTOR) otherwise.
//   - NaN when neither available; engine defaults chevron to north-pointing.

package com.openflightp.ui;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Bundle;
import android.os.Looper;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.core.content.ContextCompat;

/**
 * Bridges Android {@link LocationManager} (GPS + network) and
 * {@link SensorManager} (compass) into a single {@link OnOwnshipListener}
 * callback. The engine consumes the callback from the GL thread via
 * a JNI hop, but this class itself always invokes the listener on the
 * main thread (the {@link Looper} passed to
 * {@link LocationManager#requestLocationUpdates}).
 *
 * <p>Lifecycle: callers must invoke {@link #onResume()} when the host
 * Activity becomes visible and {@link #onPause()} when it is paused.
 * {@link #onResume()} is a no-op if fine-location permission has not
 * been granted, so it is safe to call before the permission flow
 * resolves.
 */
public final class LocationProvider
        implements LocationListener, SensorEventListener {

    /**
     * Callback invoked when a new ownship reading arrives. Always
     * delivered on the main thread.
     */
    public interface OnOwnshipListener {
        /**
         * @param lat            latitude in degrees, north-positive
         * @param lon            longitude in degrees, east-positive
         * @param headingDeg     heading in degrees, 0=N 90=E; -1.0 if unknown
         * @param speedMps       ground speed in metres per second
         * @param altitudeMSLFt  ownship altitude above mean sea level,
         *                       in feet. 0 if the Location did not
         *                       carry an altitude fix (network
         *                       providers often omit it).
         * @param valid          true once at least one location fix has arrived
         */
        void onOwnship(double lat, double lon, double headingDeg,
                       double speedMps, double altitudeMSLFt,
                       boolean valid);
    }

    /** Below this GPS speed, the GPS course is unreliable — use compass. */
    private static final float MIN_SPEED_FOR_GPS_COURSE_MPS = 2.0f;

    /** Metres → feet. 1 m = 3.28084 ft (exact, NIST). */
    private static final double METERS_TO_FEET = 3.28084;

    private static final long GPS_MIN_TIME_MS = 1000L;
    private static final float GPS_MIN_DISTANCE_M = 5.0f;
    private static final long NETWORK_MIN_TIME_MS = 5000L;
    private static final float NETWORK_MIN_DISTANCE_M = 50.0f;

    private final Context ctx;
    private final OnOwnshipListener listener;

    private LocationManager lm;
    private SensorManager sm;
    @Nullable private Sensor rotationSensor;

    private float lastCompassHeading = Float.NaN;
    private boolean subscribed = false;

    public LocationProvider(Context ctx, OnOwnshipListener listener) {
        this.ctx = ctx;
        this.listener = listener;
    }

    /**
     * @return true if {@code ACCESS_FINE_LOCATION} has been granted.
     *         Callers should defer {@link #onResume()} until this is true
     *         (typically via the runtime permission flow).
     */
    public boolean hasPermission() {
        return ContextCompat.checkSelfPermission(ctx, Manifest.permission.ACCESS_FINE_LOCATION)
                == PackageManager.PERMISSION_GRANTED;
    }

    /**
     * Begin receiving location + sensor updates. No-op if fine-location
     * permission is missing. If a {@link SecurityException} is thrown
     * by the underlying {@link LocationManager} (e.g. permission
     * revoked concurrently), the subscription is left in a known-good
     * state.
     */
    public void onResume() {
        if (!hasPermission()) return;
        lm = (LocationManager) ctx.getSystemService(Context.LOCATION_SERVICE);
        if (lm == null) return;
        sm = (SensorManager) ctx.getSystemService(Context.SENSOR_SERVICE);
        rotationSensor = (sm == null) ? null : sm.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR);
        try {
            lm.requestLocationUpdates(LocationManager.GPS_PROVIDER,
                    GPS_MIN_TIME_MS, GPS_MIN_DISTANCE_M,
                    this, Looper.getMainLooper());
            lm.requestLocationUpdates(LocationManager.NETWORK_PROVIDER,
                    NETWORK_MIN_TIME_MS, NETWORK_MIN_DISTANCE_M,
                    this, Looper.getMainLooper());
        } catch (SecurityException e) {
            return;
        }
        if (rotationSensor != null) {
            sm.registerListener(this, rotationSensor, SensorManager.SENSOR_DELAY_UI);
        }
        subscribed = true;
    }

    /** Stop receiving updates. Safe to call when not subscribed. */
    public void onPause() {
        if (lm != null && subscribed) {
            try {
                lm.removeUpdates(this);
            } catch (SecurityException ignored) {}
        }
        if (sm != null && rotationSensor != null) {
            sm.unregisterListener(this);
        }
        subscribed = false;
        lastCompassHeading = Float.NaN;
    }

    /** @return true if {@link #onResume()} succeeded and updates are flowing. */
    public boolean isSubscribed() {
        return subscribed;
    }

    @Override
    public void onLocationChanged(@NonNull Location loc) {
        float heading = computeHeading(loc);
        double headingDeg = Float.isNaN(heading) ? -1.0 : (double) heading;
        // Android reports altitude in metres; the alerts pipeline
        // expects feet. hasAltitude() guards against the (rare) case
        // where the Location omits an altitude fix — we then fall
        // back to 0.0 which the AlertEvaluator treats as "on the
        // ground", so every in-cone obstacle still fires a RED. That
        // is a conservative failure mode (better false alarm than
        // missed one).
        final double altitudeMSLFt = loc.hasAltitude()
                ? loc.getAltitude() * METERS_TO_FEET
                : 0.0;
        listener.onOwnship(loc.getLatitude(), loc.getLongitude(),
                           headingDeg, loc.getSpeed(), altitudeMSLFt, true);
    }

    @Override
    public void onSensorChanged(SensorEvent ev) {
        if (ev.sensor.getType() != Sensor.TYPE_ROTATION_VECTOR) return;
        float[] rot = new float[9];
        SensorManager.getRotationMatrixFromVector(rot, ev.values);
        float[] orient = new float[3];
        SensorManager.getOrientation(rot, orient);
        // orient[0] is azimuth (yaw around Z), radians CCW from magnetic north.
        lastCompassHeading = (float) Math.toDegrees(orient[0]);
    }

    @Override public void onAccuracyChanged(Sensor s, int accuracy) {}
    @Override public void onProviderEnabled(@NonNull String provider) {}
    @Override public void onProviderDisabled(@NonNull String provider) {}
    @Override public void onStatusChanged(String provider, int status, Bundle extras) {}

    /**
     * Pick the best available heading. GPS course wins when the ownship
     * is moving faster than the threshold (avoids standing-still drift);
     * otherwise fall back to the compass heading most recently seen.
     */
    private float computeHeading(Location loc) {
        if (loc.hasSpeed() && loc.getSpeed() >= MIN_SPEED_FOR_GPS_COURSE_MPS
                && loc.hasBearing()) {
            return loc.getBearing();
        }
        return lastCompassHeading;
    }
}