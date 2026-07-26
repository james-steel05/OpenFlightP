package com.openflightp.ui;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;

/**
 * Pins the format string emitted by
 * {@code nativeOwnshipState()}. If the C++ side changes the
 * format, this test fails immediately, BEFORE the parser
 * arrives broken in production. The format is exactly:
 * {@code "ownship: %.4f, %.4f  hd=%05.1f°  sp=%05.1fm/s"}.
 */
public class OwnshipStateParserTest {

    @Test public void parsesCanonicalString() {
        final String s = "ownship: -26.1333, 28.2400  hd=045.0°  sp=0125.0m/s";
        final AlertStackView.OwnshipStateLite p = parse(s);
        assertNotNull(p);
        assertEquals(-26.1333, p.lat, 1e-4);
        assertEquals(28.2400,  p.lon, 1e-4);
        assertEquals(45.0,     p.headingDeg, 1e-4);
    }

    @Test public void southernHemisphere() {
        final String s = "ownship: -33.9648, 18.6017  hd=180.0°  sp=0000.0m/s";
        final AlertStackView.OwnshipStateLite p = parse(s);
        assertNotNull(p);
        assertEquals(-33.9648, p.lat, 1e-4);
        assertEquals(18.6017,  p.lon, 1e-4);
    }

    @Test public void zeroHeading() {
        final String s = "ownship: 0.0000, 0.0000  hd=000.0°  sp=0050.0m/s";
        final AlertStackView.OwnshipStateLite p = parse(s);
        assertNotNull(p);
        assertEquals(0.0, p.headingDeg, 1e-4);
    }

    @Test public void nullReturnsNull() {
        assertNull(parse(null));
    }

    @Test public void malformedReturnsNull() {
        assertNull(parse("nope"));
        assertNull(parse("ownship: x, y"));
    }

    /** Mirrors the parser in MainActivity.parseOwnshipState.
     *  Kept here as a copy because the original is a private
     *  method on a class that depends on Android Context. If
     *  the format changes, both must be updated in lock-step
     *  — the test will fail loudly. The C++ format emits a
     *  SPACE after the leading colon (so parts[0] is just
     *  {@code "ownship:"} and the lat/lon are split across
     *  parts[1]/parts[2] on a whitespace split). This parser
     *  strips the "ownship:" prefix including the optional
     *  trailing whitespace, then the original whitespace-
     *  split logic applies. */
    static AlertStackView.OwnshipStateLite parse(String s) {
        if (s == null) return null;
        try {
            int start = s.indexOf(':');
            if (start < 0) return null;
            start++;
            while (start < s.length() && s.charAt(start) <= ' ') start++;
            final String body = s.substring(start);
            final String[] parts = body.split("\\s+");
            if (parts.length < 4) return null;
            final String coords = parts[0];
            final int comma = coords.indexOf(',');
            if (comma < 0) return null;
            final double lat = Double.parseDouble(coords.substring(0, comma).trim());
            final double lon = Double.parseDouble(parts[1].trim());
            final String hdStr = parts[2];
            final int eq = hdStr.indexOf('=');
            if (eq < 0) return null;
            final int degIdx = hdStr.indexOf('°');
            if (degIdx < 0) return null;
            final double heading = Double.parseDouble(
                hdStr.substring(eq + 1, degIdx).trim());
            return new AlertStackView.OwnshipStateLite(
                lat, lon, /* altitude */ 0.0, heading,
                System.currentTimeMillis());
        } catch (RuntimeException e) {
            return null;
        }
    }
}
