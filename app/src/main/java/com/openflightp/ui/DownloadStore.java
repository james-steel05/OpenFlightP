package com.openflightp.ui;

import android.content.Context;
import android.util.Log;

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
 * User-saved download regions, persisted as JSON in the app's private
 * files dir ({@code /data/data/com.openflightp/files/downloads.json}).
 *
 * <p>Storage shape (stable; mirrors {@link FlightPlanStore} so the two
 * stores feel like the same family — version + active id + a typed
 * array of entries):
 * <pre>
 * {
 *   "version": 1,
 *   "active": 2,
 *   "downloads": [
 *     {
 *       "id": 1, "name": "Download 1",
 *       "minLat": -26.5, "minLon": 27.5, "maxLat": -26.0, "maxLon": 28.5,
 *       "zoomMin": 7, "zoomMax": 11,
 *       "fileName": "region_1700000000000.mbtiles"
 *     },
 *     {
 *       "id": 2, "name": "Download 2",
 *       "minLat": -33.0, "minLon": 19.0, "maxLat": -32.0, "maxLon": 20.5,
 *       "zoomMin": 7, "zoomMax": 11,
 *       "fileName": "region_1700000000001.mbtiles"
 *     }
 *   ]
 * }
 * </pre>
 *
 * <p>Ids are 1-based, allocated monotonically on insert. The active
 * id is the one currently drawn on the map (the green translucent
 * bbox). No migration: the on-disk format is {@code version: 1}; a
 * corrupt or missing file is treated as "no downloads" rather than
 * a crash.
 */
public final class DownloadStore {

    private static final String TAG = "DownloadStore";
    private static final String FILE_NAME = "downloads.json";
    private static final int SCHEMA_VERSION = 1;

    /** One user-saved download region. Immutable from the outside. */
    public static final class Download {
        public final int id;
        public final String name;
        public final double minLat;
        public final double minLon;
        public final double maxLat;
        public final double maxLon;
        public final int zoomMin;
        public final int zoomMax;
        public final String fileName;

        Download(int id, String name,
                 double minLat, double minLon,
                 double maxLat, double maxLon,
                 int zoomMin, int zoomMax, String fileName) {
            this.id = id;
            this.name = name;
            this.minLat = minLat;
            this.minLon = minLon;
            this.maxLat = maxLat;
            this.maxLon = maxLon;
            this.zoomMin = zoomMin;
            this.zoomMax = zoomMax;
            this.fileName = fileName;
        }
    }

    // ---- Backing state --------------------------------------------------

    private final Context appContext;
    private final List<Download> downloads = new ArrayList<>();
    private int nextId = 1;
    private int activeId = 0; // 0 = none

    public DownloadStore(Context context) {
        this.appContext = context.getApplicationContext();
        load();
    }

    // ---- Read API --------------------------------------------------------

    public List<Download> downloads() { return downloads; }
    public int activeId() { return activeId; }
    public Download activeDownload() {
        for (Download d : downloads) if (d.id == activeId) return d;
        return null;
    }

    // ---- Write API -------------------------------------------------------

    /**
     * Create a new download entry. Returns the new id (1-based). Saves
     * to disk and sets the new entry as active so the user sees the
     * green highlight on the map immediately.
     */
    public synchronized int create(String name,
                                   double minLat, double minLon,
                                   double maxLat, double maxLon,
                                   int zoomMin, int zoomMax,
                                   String fileName) {
        if (name == null) name = defaultName(downloads.size() + 1);
        name = name.trim();
        if (name.isEmpty()) name = defaultName(downloads.size() + 1);
        final int id = nextId++;
        downloads.add(new Download(id, name,
            minLat, minLon, maxLat, maxLon,
            zoomMin, zoomMax, fileName));
        activeId = id;
        save();
        return id;
    }

    /** Remove the download with `id`. Resets activeId if it matched. */
    public synchronized void delete(int id) {
        for (int i = 0; i < downloads.size(); ++i) {
            if (downloads.get(i).id == id) {
                downloads.remove(i);
                if (activeId == id) activeId = 0;
                save();
                return;
            }
        }
    }

    /** Set the active download. 0 = none. Saves to disk. */
    public synchronized void setActive(int id) {
        if (id == 0) { activeId = 0; save(); return; }
        for (Download d : downloads) {
            if (d.id == id) { activeId = id; save(); return; }
        }
    }

    private static String defaultName(int n) {
        return "Download " + n;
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
        downloads.clear();
        nextId = 1;
        activeId = 0;
        final JSONArray arr = root.optJSONArray("downloads");
        if (arr != null) {
            for (int i = 0; i < arr.length(); ++i) {
                final JSONObject o = arr.getJSONObject(i);
                final int id = o.getInt("id");
                final String name = o.optString("name", defaultName(i + 1));
                final double minLat = o.getDouble("minLat");
                final double minLon = o.getDouble("minLon");
                final double maxLat = o.getDouble("maxLat");
                final double maxLon = o.getDouble("maxLon");
                final int zoomMin = o.optInt("zoomMin", 7);
                final int zoomMax = o.optInt("zoomMax", 11);
                final String fileName = o.optString("fileName", "");
                downloads.add(new Download(id, name,
                    minLat, minLon, maxLat, maxLon,
                    zoomMin, zoomMax, fileName));
                if (id >= nextId) nextId = id + 1;
            }
        }
        activeId = root.optInt("active", 0);
        if (activeId != 0) {
            boolean found = false;
            for (Download d : downloads) if (d.id == activeId) { found = true; break; }
            if (!found) activeId = 0;
        }
    }

    private void save() {
        try {
            final JSONArray arr = new JSONArray();
            for (Download d : downloads) {
                final JSONObject o = new JSONObject();
                o.put("id", d.id);
                o.put("name", d.name);
                o.put("minLat", d.minLat);
                o.put("minLon", d.minLon);
                o.put("maxLat", d.maxLat);
                o.put("maxLon", d.maxLon);
                o.put("zoomMin", d.zoomMin);
                o.put("zoomMax", d.zoomMax);
                o.put("fileName", d.fileName);
                arr.put(o);
            }
            final JSONObject root = new JSONObject();
            root.put("version", SCHEMA_VERSION);
            root.put("active", activeId);
            root.put("downloads", arr);
            try (FileOutputStream out = new FileOutputStream(file())) {
                out.write(root.toString(2).getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException | JSONException ex) {
            Log.w(TAG, "save: " + ex.getMessage());
        }
    }
}
