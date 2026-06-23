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

import androidx.annotation.NonNull;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;

public class HttpClient {

    /** Hard cap on the response body size. 4 MB. */
    public static final int MAX_RESPONSE_BYTES = 4 * 1024 * 1024;

    /** Read buffer size for the streaming body copy. */
    public static final int READ_CHUNK_BYTES = 16 * 1024;

    /**
     * Fetches a URL and returns the raw response body bytes. Returns an
     * empty array on any error — the native caller treats empty as a
     * fetch failure and surfaces the gap to the tile pipeline.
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

            final int code = conn.getResponseCode();
            if (code < 200 || code >= 300) {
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
                    return new byte[0];
                }
                out.write(buf, 0, n);
            }
            return out.toByteArray();
        } catch (IOException e) {
            return new byte[0];
        } finally {
            if (in != null)  try { in.close();  } catch (IOException ignored) {}
            if (conn != null) conn.disconnect();
        }
    }
}
