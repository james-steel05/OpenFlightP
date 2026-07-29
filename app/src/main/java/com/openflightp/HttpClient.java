// HttpClient.java — network fetcher for the native engine (M2 / Step 2)
//
// Satisfies: H-FR-01 (Remote Server Fetch — uses HttpURLConnection so we
//            avoid depending on a C-only network library that the NDK
//            r27 sysroot does not ship.)
//
// All work happens on whatever thread the native side calls fetch() on.
// In production, the native engine queues fetch() calls onto a worker
// thread, so this method never runs on the UI thread.

package com.openflightp;

import android.util.Log;
import androidx.annotation.NonNull;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;

public class HttpClient {

    private static final String TAG = "AviationHttp";

    /** Hard cap on the response body size. 4 MB. */
    public static final int MAX_RESPONSE_BYTES = 4 * 1024 * 1024;

    /** Read buffer size for the streaming body copy. */
    public static final int READ_CHUNK_BYTES = 16 * 1024;

    /**
     * Identifying User-Agent. OSM's tile usage policy
     * (https://operations.osmfoundation.org/policies/tiles/) requires a
     * unique UA that includes a contact — we set the app name + version
     * so the policy is satisfied and the request is not rejected with
     * 403. The contact points at the upstream project repository; if
     * you fork or redistribute, update the URL/email so OSM's abuse
     * team can reach a real human.
     */
    private static final String USER_AGENT =
            "OpenFlightP/1.0 (+https://github.com/openflightp/openflightp)";

    /**
     * Fetches a URL and returns the raw response body bytes. Returns an
     * empty array on any error — the native caller treats empty as a
     * fetch failure and surfaces the gap to the tile pipeline.
     *
     * <p>Logs the URL, HTTP response code, and byte count at INFO level
     * so developers can verify the download pipeline from {@code logcat}.
     */
    public byte[] fetch(@NonNull String urlString) {
        HttpURLConnection conn = null;
        InputStream in = null;
        try {
            URL url = new URL(urlString);
            conn = (HttpURLConnection) url.openConnection();
            conn.setConnectTimeout(8_000);
            conn.setReadTimeout(8_000);
            conn.setRequestMethod("GET");
            conn.setInstanceFollowRedirects(true);
            // Identify the app to the upstream tile server — required by
            // OSM's tile usage policy; without this we get HTTP 403.
            conn.setRequestProperty("User-Agent", USER_AGENT);

            final int code = conn.getResponseCode();
            Log.i(TAG, "[HTTP] " + code + "  " + urlString);

            if (code < 200 || code >= 300) {
                Log.w(TAG, "  -> HTTP " + code + " (non-2xx); returning empty");
                return new byte[0];
            }
            in = conn.getInputStream();
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            final byte[] buf = new byte[READ_CHUNK_BYTES];
            int total = 0;
            int n;
            while ((n = in.read(buf)) > 0) {
                total += n;
                if (total > MAX_RESPONSE_BYTES) {
                    Log.w(TAG, "  -> body exceeds " + MAX_RESPONSE_BYTES + " bytes; truncating");
                    return new byte[0];
                }
                out.write(buf, 0, n);
            }
            final byte[] result = out.toByteArray();
            Log.i(TAG, "  -> " + result.length + " bytes");
            return result;
        } catch (IOException e) {
            Log.e(TAG, "  -> IOException: " + e.getMessage() + "  url=" + urlString);
            return new byte[0];
        } finally {
            if (in != null)  try { in.close();  } catch (IOException ignored) {}
            if (conn != null) conn.disconnect();
        }
    }
}
