package com.openflightp.ui;

import android.app.Activity;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.openflightp.MainActivity;
import com.openflightp.R;

import java.util.ArrayList;
import java.util.List;

/**
 * Flight plan editor. A full-screen page that takes over the
 * activity root and manages three point slots (Start, 0..N
 * Waypoints, End) plus a name field.
 *
 * <p>Flow per the user spec:
 * <ol>
 *   <li>User taps a +Add button.</li>
 *   <li>The editor hides itself, switches the map into pick mode,
 *       and shows a "long-press to drop point" toast / instruction.</li>
 *   <li>User long-presses the map. The picked lat/lon flows back
 *       into the editor's slot, the editor re-shows, and pick mode
 *       is cleared.</li>
 *   <li>User keeps adding waypoints until they press Save, which
 *       writes to {@link FlightPlanStore} (persists to JSON + pushes
 *       to engine) and returns to the list panel.</li>
 * </ol>
 *
 * <p>Id = 0 means "new plan"; non-zero means "edit existing".
 * Editing populates the fields from the stored plan; saving
 * reuses the id so the entry is replaced in place. Removing a
 * waypoint just drops it from the in-memory list; no disk
 * mutation happens until Save.
 */
public final class FlightPlanEditorPanel {

    /** Which point slot is being filled when the user is in pick mode. */
    private enum Slot { Start, Waypoint, End }

    private final Activity activity;
    private final ViewGroup root;
    private final MainActivity main;

    private View panelView;
    private boolean open = false;
    private int editingId = 0; // 0 = new plan, otherwise the store id

    // Working state — kept in memory until Save. Re-built each time
    // open() is called so the editor never displays stale data after
    // a Save / Discard cycle.
    private double[] lat = new double[2];
    private double[] lon = new double[2];
    private boolean[] set = new boolean[2];
    private final List<int[]> waypointIdx = new ArrayList<>(); // pairs [i, j] of (lat[], lon[]) indices
    private Slot pendingSlot = null;
    private int pendingWaypointPos = -1; // when pendingSlot == Waypoint, the new waypoint's index

    public FlightPlanEditorPanel(Activity activity, ViewGroup root) {
        this.activity = activity;
        this.root = root;
        this.main = (MainActivity) activity;
    }

    public boolean isOpen() { return open; }

    /**
     * Open the editor. {@code existingId} = 0 means a brand new
     * plan; non-zero means edit the plan with that id (the
     * fields are populated from the store).
     */
    public void open(int existingId) {
        if (panelView == null) {
            panelView = LayoutInflater.from(activity)
                    .inflate(R.layout.view_flight_plan_editor, root, false);
            wireControls();
        }
        // Reset state. open() is called once per editor session;
        // the user can Save to commit, or close the editor (X)
        // to discard.
        editingId = existingId;
        lat = new double[Math.max(2, 1)];
        lon = new double[Math.max(2, 1)];
        set = new boolean[2];
        waypointIdx.clear();
        if (existingId == 0) {
            // New plan. Re-allocate to 2 slots (Start, End).
            lat = new double[2];
            lon = new double[2];
            set = new boolean[2];
        } else {
            final FlightPlanStore.Plan p = findPlan(existingId);
            if (p != null) {
                // Start + End are slots 0 + 1; waypoints are at 2..N-1.
                final int total = p.pointCount();
                if (total >= 2) {
                    lat = new double[total];
                    lon = new double[total];
                    set = new boolean[total];
                    for (int k = 0; k < total; ++k) {
                        lat[k] = p.latDD[k];
                        lon[k] = p.lonDD[k];
                        set[k] = true;
                    }
                    for (int k = 1; k < total - 1; ++k) {
                        waypointIdx.add(new int[]{k, k});
                    }
                }
                ((EditText) panelView.findViewById(R.id.fp_edit_name))
                        .setText(p.name);
            } else {
                editingId = 0;
            }
        }
        if (root.indexOfChild(panelView) < 0) {
            root.addView(panelView);
        }
        panelView.setVisibility(View.VISIBLE);
        renderAll();
        open = true;
    }

    public void close() {
        if (!open) return;
        // Cancel any in-flight pick so the map doesn't drop a
        // point into a slot the editor has abandoned.
        cancelPendingPick();
        if (panelView != null) {
            panelView.setVisibility(View.GONE);
            root.removeView(panelView);
        }
        // Return to the list panel if it was open before us —
        // the user closed without saving, so we leave the
        // store untouched.
        if (main.flightPlanListPanel() != null) {
            main.flightPlanListPanel().refresh();
        }
        open = false;
    }

    // ---- internals -------------------------------------------------------

    private void wireControls() {
        panelView.findViewById(R.id.fp_edit_close)
                .setOnClickListener(v -> close());
        panelView.findViewById(R.id.fp_edit_start_btn)
                .setOnClickListener(v -> requestPick(Slot.Start, -1));
        panelView.findViewById(R.id.fp_edit_waypoint_btn)
                .setOnClickListener(v -> requestPick(Slot.Waypoint,
                        waypointIdx.size())); // append at end
        panelView.findViewById(R.id.fp_edit_end_btn)
                .setOnClickListener(v -> requestPick(Slot.End, -1));
        panelView.findViewById(R.id.fp_edit_save)
                .setOnClickListener(v -> save());
    }

    private void renderAll() {
        renderStartEnd();
        renderWaypoints();
    }

    private void renderStartEnd() {
        final TextView startV = panelView.findViewById(R.id.fp_edit_start_value);
        final TextView endV   = panelView.findViewById(R.id.fp_edit_end_value);
        startV.setText(set[0] ? formatLatLon(lat[0], lon[0]) : "Not set");
        startV.setTextColor(set[0] ? 0xFFFFFFFF : 0xFF808080);
        final int lastIdx = lastIndex();
        endV.setText(set[lastIdx]
                ? formatLatLon(lat[lastIdx], lon[lastIdx])
                : "Not set");
        endV.setTextColor(set[lastIdx] ? 0xFFFFFFFF : 0xFF808080);
    }

    private void renderWaypoints() {
        final LinearLayout container =
                panelView.findViewById(R.id.fp_edit_waypoints);
        container.removeAllViews();
        for (int i = 0; i < waypointIdx.size(); ++i) {
            final int[] pair = waypointIdx.get(i);
            final int storageIdx = pair[0];
            final View row = LayoutInflater.from(activity)
                    .inflate(R.layout.item_flight_plan_waypoint,
                            container, false);
            final TextView idx = row.findViewById(R.id.fp_wp_index);
            final TextView val = row.findViewById(R.id.fp_wp_value);
            final TextView rm  = row.findViewById(R.id.fp_wp_remove);
            idx.setText((i + 1) + ".");
            val.setText(formatLatLon(lat[storageIdx], lon[storageIdx]));
            final int removePos = i;
            rm.setOnClickListener(v -> {
                // Drop the storage slot by shifting everything
                // after it down by 1, then rebuild the index list.
                final int dropStorage = waypointIdx.get(removePos)[0];
                shiftLeftFrom(dropStorage);
                waypointIdx.remove(removePos);
                // If the user removes a waypoint they were about
                // to re-pick, clear the pending state.
                if (pendingSlot == Slot.Waypoint
                        && pendingWaypointPos == removePos) {
                    cancelPendingPick();
                }
                renderAll();
            });
            container.addView(row);
        }
    }

    /**
     * Shift lat/lon/set arrays one slot to the left starting at
     * {@code start}, dropping the slot at {@code start}. The total
     * length goes down by 1; we then re-extend the End slot to the
     * new last position. Done in-place so the references in
     * {@link #waypointIdx} stay valid (the storage indices in the
     * list are unchanged for entries before the drop, and we
     * decrement by 1 for entries after).
     */
    private void shiftLeftFrom(int start) {
        final int n = lat.length;
        for (int k = start; k < n - 1; ++k) {
            lat[k] = lat[k + 1];
            lon[k] = lon[k + 1];
            set[k] = set[k + 1];
        }
        // Resize down by 1.
        final double[] nlat = new double[n - 1];
        final double[] nlon = new double[n - 1];
        final boolean[] nset = new boolean[n - 1];
        System.arraycopy(lat, 0, nlat, 0, n - 1);
        System.arraycopy(lon, 0, nlon, 0, n - 1);
        System.arraycopy(set, 0, nset, 0, n - 1);
        lat = nlat; lon = nlon; set = nset;
        // Decrement the storage index for every waypoint at or
        // after the drop position.
        for (int[] pair : waypointIdx) {
            if (pair[0] > start) pair[0] -= 1;
        }
    }

    private int lastIndex() { return lat.length - 1; }

    private void requestPick(Slot slot, int waypointPos) {
        pendingSlot = slot;
        pendingWaypointPos = waypointPos;
        panelView.setVisibility(View.GONE);
        final MapGLSurfaceView map = main.mapView();
        if (map != null) {
            map.setPickMode((latPicked, lonPicked) -> {
                onPickReturned(latPicked, lonPicked);
            });
        }
    }

    private void cancelPendingPick() {
        final MapGLSurfaceView map = main.mapView();
        if (map != null) map.setPickMode(null);
        pendingSlot = null;
        pendingWaypointPos = -1;
    }

    private void onPickReturned(double latPicked, double lonPicked) {
        final Slot slot = pendingSlot;
        pendingSlot = null;
        // Clear pick mode regardless of what slot we were filling
        // — the listener is one-shot.
        final MapGLSurfaceView map = main.mapView();
        if (map != null) map.setPickMode(null);

        if (slot == null) return;

        if (slot == Slot.Start) {
            lat[0] = latPicked;
            lon[0] = lonPicked;
            set[0] = true;
        } else if (slot == Slot.End) {
            final int last = lastIndex();
            lat[last] = latPicked;
            lon[last] = lonPicked;
            set[last] = true;
        } else {
            // Waypoint — insert at the requested position. Append
            // at end if the user picked via the +Add Waypoint
            // button (pendingWaypointPos == current size).
            final int insertAt = pendingWaypointPos >= 0
                    ? pendingWaypointPos : waypointIdx.size();
            insertWaypoint(insertAt, latPicked, lonPicked);
        }
        pendingWaypointPos = -1;
        // Re-show the editor. If it was already removed (race
        // with the user pressing X), bail.
        if (panelView == null) return;
        if (root.indexOfChild(panelView) < 0) {
            root.addView(panelView);
        }
        panelView.setVisibility(View.VISIBLE);
        renderAll();
    }

    private void insertWaypoint(int position, double latPicked, double lonPicked) {
        // The waypoint storage is interleaved with Start/End. Start
        // is index 0, End is the last index, waypoints are the
        // middle slots in order. Insert at storage index
        // 1 + position (0-based waypoint position).
        final int storageIdx = 1 + position;
        final int n = lat.length;
        final double[] nlat = new double[n + 1];
        final double[] nlon = new double[n + 1];
        final boolean[] nset = new boolean[n + 1];
        System.arraycopy(lat, 0, nlat, 0, storageIdx);
        System.arraycopy(lon, 0, nlon, 0, storageIdx);
        System.arraycopy(set, 0, nset, 0, storageIdx);
        nlat[storageIdx] = latPicked;
        nlon[storageIdx] = lonPicked;
        nset[storageIdx] = true;
        System.arraycopy(lat, storageIdx, nlat, storageIdx + 1, n - storageIdx);
        System.arraycopy(lon, storageIdx, nlon, storageIdx + 1, n - storageIdx);
        System.arraycopy(set, storageIdx, nset, storageIdx + 1, n - storageIdx);
        lat = nlat; lon = nlon; set = nset;
        // Bump every waypoint's storage index by 1 if it was at
        // or after the insertion point.
        for (int[] pair : waypointIdx) {
            if (pair[0] >= storageIdx) pair[0] += 1;
        }
        waypointIdx.add(position, new int[]{storageIdx, storageIdx});
    }

    private void save() {
        try {
            // Validate: must have a name, a start, an end.
            final EditText nameField = panelView.findViewById(R.id.fp_edit_name);
            final String name = nameField.getText() != null
                    ? nameField.getText().toString().trim() : "";
            if (name.isEmpty()) {
                nameField.setError("Required");
                return;
            }
            if (!set[0]) {
                android.widget.Toast.makeText(activity,
                        "Add a start point first", android.widget.Toast.LENGTH_SHORT).show();
                return;
            }
            if (!set[lastIndex()]) {
                android.widget.Toast.makeText(activity,
                        "Add an end point first", android.widget.Toast.LENGTH_SHORT).show();
                return;
            }
            // Build the final point arrays in order: Start, waypoints, End.
            final int total = lat.length;
            final double[] flatLat = new double[total];
            final double[] flatLon = new double[total];
            for (int k = 0; k < total; ++k) {
                flatLat[k] = lat[k];
                flatLon[k] = lon[k];
            }
            final FlightPlanStore store = main.flightPlanStore();
            if (editingId == 0) {
                final int newId = store.create(name, flatLat, flatLon);
                store.setActive(newId);
            } else {
                store.update(editingId, name, flatLat, flatLon);
                store.setActive(editingId);
            }
            store.pushActiveToNative(main);
            close();
            // Reopen the list so the user sees their just-saved plan
            // highlighted.
            if (main.flightPlanListPanel() != null) {
                main.flightPlanListPanel().show();
            }
        } catch (Throwable t) {
            android.util.Log.e("FlightPlanEditor",
                    "save failed: " + t.getMessage(), t);
            android.widget.Toast.makeText(activity,
                    "Save failed: " + t.getMessage(),
                    android.widget.Toast.LENGTH_LONG).show();
        }
    }

    private FlightPlanStore.Plan findPlan(int id) {
        for (FlightPlanStore.Plan p : main.flightPlanStore().plans()) {
            if (p.id == id) return p;
        }
        return null;
    }

    private static String formatLatLon(double lat, double lon) {
        return String.format(java.util.Locale.US,
                "%.4f°, %.4f°", lat, lon);
    }
}
