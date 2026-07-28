package com.openflightp.ui;

import android.content.Context;
import android.util.Log;

import com.openflightp.MainActivity;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * User-saved flight plans, persisted as JSON in the app's private
 * files dir ({@code /data/data/com.openflightp/files/flightplans.json}).
 *
 * <p>Storage shape (stable; the JNI side does NOT parse this file —
 * it just receives a flat int/float array from {@link #pushActiveToNative}):
 * <pre>
 * {
 *   "version": 1,
 *   "active": 2,
 *   "plans": [
 *     { "id": 1, "name": "Test hop", "points": [[-25.7, 27.7], [-25.8, 27.8]] },
 *     { "id": 2, "name": "Coast run", "points": [[-25.0, 28.0]] }
 *   ]
 * }
 * </pre>
 *
 * <p>Ids are 1-based, allocated monotonically on insert. The
 * active id is the one currently drawn on the map. The list panel
 * reads {@link #plans()} + {@link #activeId()} to render itself;
 * the editor calls {@link #create}, {@link #update}, {@link #delete}
 * as the user works.
 *
 * <p>No migration: the on-disk format is {@code version: 1}. If we
 * ever change it, bump the version + write a {@code migrateV1toV2}
 * step here. Until then, a corrupt or missing file is treated as
 * "no plans" rather than a crash.
 */
public final class FlightPlanStore {

    private static final String TAG = "FlightPlanStore";
    private static final String FILE_NAME = "flightplans.json";
    private static final int SCHEMA_VERSION = 1;

    /** One user-saved plan. Immutable from the outside; rebuilt on update. */
    public static final class Plan {
        public final int id;
        public final String name;
        public final double[] latDD;
        public final double[] lonDD;

        Plan(int id, String name, double[] latDD, double[] lonDD) {
            this.id = id;
            this.name = name;
            this.latDD = latDD;
            this.lonDD = lonDD;
        }

        public int pointCount() { return latDD.length; }
    }

    // ---- Backing state --------------------------------------------------

    private final Context appContext;
    private final List<Plan> plans = new ArrayList<>();
    private int nextId = 1;
    private int activeId = 0; // 0 = none

    public FlightPlanStore(Context context) {
        // context.getApplicationContext() so the store survives
        // activity destruction; the file is owned by the app, not
        // the activity.
        this.appContext = context.getApplicationContext();
        load();
    }

    // ---- Read API --------------------------------------------------------

    public List<Plan> plans() { return plans; }
    public int activeId() { return activeId; }
    public Plan activePlan() {
        for (Plan p : plans) if (p.id == activeId) return p;
        return null;
    }

    // ---- Write API -------------------------------------------------------

    /**
     * Create a new plan from name + point arrays. The point arrays
     * are copied. Returns the new id (1-based). Saves to disk.
     */
    public synchronized int create(String name, double[] latDD, double[] lonDD) {
        if (name == null) name = "Untitled";
        name = name.trim();
        if (name.isEmpty()) name = "Untitled";
        final int id = nextId++;
        plans.add(new Plan(id, name, latDD.clone(), lonDD.clone()));
        save();
        return id;
    }

    /**
     * Replace the plan with `id` with the given name + points. No-op
     * if the id is unknown. Saves to disk.
     */
    public synchronized void update(int id, String name,
                                    double[] latDD, double[] lonDD) {
        for (int i = 0; i < plans.size(); ++i) {
            final Plan p = plans.get(i);
            if (p.id == id) {
                final String trimmed = (name == null ? "Untitled" : name.trim());
                plans.set(i, new Plan(id,
                    trimmed.isEmpty() ? "Untitled" : trimmed,
                    latDD.clone(), lonDD.clone()));
                save();
                return;
            }
        }
    }

    /** Remove the plan with `id`. Resets activeId if it matched. */
    public synchronized void delete(int id) {
        for (int i = 0; i < plans.size(); ++i) {
            if (plans.get(i).id == id) {
                plans.remove(i);
                if (activeId == id) activeId = 0;
                save();
                return;
            }
        }
    }

    /** Set the active plan. 0 = none. Saves to disk. */
    public synchronized void setActive(int id) {
        if (id == 0) { activeId = 0; save(); return; }
        for (Plan p : plans) {
            if (p.id == id) { activeId = id; save(); return; }
        }
        // Unknown id — leave activeId as it was.
    }

    // ---- Push to native --------------------------------------------------

    /**
     * Serialise the current plan list to the engine via the JNI
     * {@code nativeSetFlightPlans} surface, then push the active id
     * via {@code nativeSetActiveFlightPlan}. Called by MainActivity
     * after every mutation, and once on startup so the engine
     * reflects the saved state.
     */
    public void pushActiveToNative(MainActivity main) {
        if (main == null) return;
        try {
            final int n = plans.size();
            final String[] names = new String[n];
            final int[] ids = new int[n];
            final int[] counts = new int[n];
            int totalPts = 0;
            for (int i = 0; i < n; ++i) {
                final Plan p = plans.get(i);
                names[i]  = p.name;
                ids[i]    = p.id;
                counts[i] = p.pointCount();
                totalPts += p.pointCount();
            }
            final double[] pts = new double[totalPts * 2];
            int cursor = 0;
            for (Plan p : plans) {
                for (int k = 0; k < p.pointCount(); ++k) {
                    pts[cursor++] = p.latDD[k];
                    pts[cursor++] = p.lonDD[k];
                }
            }
            main.nativeSetFlightPlans(names, ids, counts, pts);
            main.nativeSetActiveFlightPlan(activeId);
        } catch (Throwable t) {
            // Don't let a JNI failure kill the activity. The store
            // is already updated on disk by save() — log and move
            // on so the user can at least see the list and re-open
            // the plan. The next push (e.g. on next mutation or
            // re-create) will retry.
            Log.e(TAG, "pushActiveToNative: " + t.getMessage(), t);
        }
    }

    // ---- Disk I/O --------------------------------------------------------

    private File file() {
        return new File(appContext.getFilesDir(), FILE_NAME);
    }

    private void load() {
        final File f = file();
        if (!f.exists()) return;
        try (FileInputStream in = new FileInputStream(f)) {
            final byte[] buf = new byte[(int) f.length()];
            int read = 0;
            while (read < buf.length) {
                final int n = in.read(buf, read, buf.length - read);
                if (n < 0) break;
                read += n;
            }
            final String json = new String(buf, 0, read, StandardCharsets.UTF_8);
            parseAndApply(json);
        } catch (Throwable t) {
            // Broad catch — a corrupt file or a parsing edge case
            // must not kill the activity. Log and continue with an
            // empty in-memory list; the next save() overwrites the
            // bad file.
            Log.w(TAG, "load: " + t.getMessage() + " — starting empty", t);
        }
    }

    private void parseAndApply(String json) throws JSONException {
        final JSONObject root = new JSONObject(json);
        final int version = root.optInt("version", 0);
        if (version != SCHEMA_VERSION) {
            Log.w(TAG, "load: unsupported version " + version + " — ignoring");
            return;
        }
        plans.clear();
        nextId = 1;
        activeId = 0;
        final JSONArray arr = root.optJSONArray("plans");
        if (arr != null) {
            for (int i = 0; i < arr.length(); ++i) {
                final JSONObject p = arr.getJSONObject(i);
                final int id = p.getInt("id");
                final String name = p.optString("name", "Untitled");
                final JSONArray pts = p.getJSONArray("points");
                final int npts = pts.length();
                final double[] lat = new double[npts];
                final double[] lon = new double[npts];
                for (int k = 0; k < npts; ++k) {
                    final JSONArray pair = pts.getJSONArray(k);
                    lat[k] = pair.getDouble(0);
                    lon[k] = pair.getDouble(1);
                }
                plans.add(new Plan(id, name, lat, lon));
                if (id >= nextId) nextId = id + 1;
            }
        }
        activeId = root.optInt("active", 0);
        // Sanity: drop the active id if it doesn't point at a real plan.
        if (activeId != 0) {
            boolean found = false;
            for (Plan p : plans) if (p.id == activeId) { found = true; break; }
            if (!found) activeId = 0;
        }
    }

    private void save() {
        try {
            final JSONArray arr = new JSONArray();
            for (Plan p : plans) {
                final JSONObject o = new JSONObject();
                o.put("id", p.id);
                o.put("name", p.name);
                final JSONArray pts = new JSONArray();
                for (int k = 0; k < p.pointCount(); ++k) {
                    final JSONArray pair = new JSONArray();
                    pair.put(p.latDD[k]);
                    pair.put(p.lonDD[k]);
                    pts.put(pair);
                }
                o.put("points", pts);
                arr.put(o);
            }
            final JSONObject root = new JSONObject();
            root.put("version", SCHEMA_VERSION);
            root.put("active", activeId);
            root.put("plans", arr);
            try (FileOutputStream out = new FileOutputStream(file())) {
                out.write(root.toString(2).getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException | JSONException ex) {
            Log.w(TAG, "save: " + ex.getMessage());
        }
    }
}
