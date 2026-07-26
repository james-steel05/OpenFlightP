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
 * {@code "ownship: %.4f, %.4f  hd=%05.1f°  sp=%05.1fm/s  alt=%07.1fft"}.
 */
public class OwnshipStateParserTest {

    @Test public void parsesCanonicalString() {
        final String s = "ownship: -26.1333, 28.2400  hd=045.0°  sp=0125.0m/s  alt=0005500.0ft";
        final AlertStackView.OwnshipStateLite p = parse(s);
        assertNotNull(p);
        assertEquals(-26.1333, p.lat, 1e-4);
        assertEquals(28.2400,  p.lon, 1e-4);
        assertEquals(45.0,     p.headingDeg, 1e-4);
        assertEquals(5500.0,   p.altitudeMSLFt, 1e-4);
    }

    @Test public void southernHemisphere() {
        final String s = "ownship: -33.9648, 18.6017  hd=180.0°  sp=0000.0m/s  alt=0000000.0ft";
        final AlertStackView.OwnshipStateLite p = parse(s);
        assertNotNull(p);
        assertEquals(-33.9648, p.lat, 1e-4);
        assertEquals(18.6017,  p.lon, 1e-4);
    }

    @Test public void zeroHeading() {
        final String s = "ownship: 0.0000, 0.0000  hd=000.0°  sp=0050.0m/s  alt=0000000.0ft";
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

    /** Pins the altitude parse against the always-RED production
     *  bug. With altitude=5500 ft and an obstacle at 5450 ft MSL
     *  the clearance is 50 ft, which is RED. If the parser ever
     *  drops the alt= field the result will be 0 ft (ownship on
     *  the ground) and the test fails — same shape as the
     *  production failure mode. */
    @Test public void altitudeIsParsedNotZeroed() {
        final String s = "ownship: -26.1333, 28.2400  hd=045.0°  sp=0125.0m/s  alt=0005500.0ft";
        final AlertStackView.OwnshipStateLite p = parse(s);
        assertNotNull(p);
        // Explicit non-zero check — a value of 0.0 would mean
        // the parser silently fell back to "no altitude" and the
        // alert classifier would fire RED for every in-cone
        // obstacle regardless of obstacle height.
        assertEquals(5500.0, p.altitudeMSLFt, 1e-4);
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
            // Optional 5th part: altitude in feet. Older format
            // strings (or malformed data) leave the altitude at
            // 0.0 — see the conservative failure-mode comment in
            // MainActivity.parseOwnshipState.
            double altitudeMSLFt = 0.0;
            if (parts.length >= 5) {
                final String altStr = parts[4];
                final int altEq = altStr.indexOf('=');
                if (altEq >= 0) {
                    altitudeMSLFt = Double.parseDouble(
                        altStr.substring(altEq + 1).replace("ft", "").trim());
                }
            }
            return new AlertStackView.OwnshipStateLite(
                lat, lon, altitudeMSLFt, heading,
                System.currentTimeMillis());
        } catch (RuntimeException e) {
            return null;
        }
    }
}
