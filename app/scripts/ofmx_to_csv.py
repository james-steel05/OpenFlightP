#!/usr/bin/env python3
"""ofmx_to_csv.py — convert the OpenFlightMaps OPMX (XML) aerodrome/helistop
records into a flat CSV suitable for AerodromeParser::parseString.

One-off script: NOT shipped in the APK. Run only when the OPMX file is
updated; commit the resulting CSV.

Usage:
    python ofmx_to_csv.py [--opmx <path>] [--out <path>]

Defaults:
    --opmx (none — caller must pass --opmx <path-to-ofmx_fa.ofmx>; the
            upstream OpenFlightMaps Southern Africa (FA) snapshot can be
            downloaded from https://openflightmaps.org and placed locally
            before running this script. The shipped
            app/src/main/assets/ZA-aerodromes.csv is already committed;
            this script is only needed when refreshing from a new OPMX
            snapshot.)
    --out  app/src/main/assets/ZA-aerodromes.csv

Output columns (header row, comma-separated):
    ICAO,Name,Type,LatDD,LonDD,ElevFt
where Type is "AD" (aerodrome) or "HP" (heliport/helistop).

Coordinate convention: north-positive lat, east-positive lon (matches the
project's slippy-map math). OPMX encodes S as a hemisphere suffix on the
geoLat/geoLong element, so we strip the suffix and negate the value for
"S" (lat) and "W" (lon). The project never sees negative-lon data; OPMX
FA (Southern Africa) is east of Greenwich, so we only need to negate
"south" latitudes.

Elevation: OPMX uses uomDistVer=FT or M; we convert metres to feet so the
C++ side stores a single unit. The project displays elevation in feet.
"""

from __future__ import annotations

import argparse
import csv
import os
import sys
import xml.etree.ElementTree as ET

# Default paths relative to repo root.
REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
# No default for --opmx. The shipped CSV is committed; this script only
# needs to run when refreshing from a new OpenFlightMaps OPMX snapshot,
# which the caller is expected to have placed somewhere on disk and will
# pass explicitly via --opmx <path>.
DEFAULT_OPMX = None
DEFAULT_OUT = os.path.join(REPO_ROOT, "app", "src", "main", "assets", "ZA-aerodromes.csv")

# Only these OPMX codeType values become overlay markers.
ALLOWED_TYPES = ("AD", "HP")


def _parse_dms(value: str, *, is_lat: bool) -> float | None:
    """Convert an OPMX geoLat/geoLong value like '33.96472222S' to decimal
    degrees, with the project's sign convention (north-positive lat,
    east-positive lon). Returns None on parse failure."""
    if not value:
        return None
    s = value.strip()
    if not s:
        return None
    sign = 1
    last = s[-1].upper()
    if last in ("N", "S", "E", "W"):
        if (is_lat and last == "S") or (not is_lat and last == "W"):
            sign = -1
        s = s[:-1]
    try:
        return sign * float(s)
    except ValueError:
        return None


def _text(elem: ET.Element | None) -> str:
    if elem is None or elem.text is None:
        return ""
    return elem.text.strip()


def _elev_feet(val_text: str, uom_text: str) -> int:
    """Return elevation in feet. OPMX uses FT or M. Records missing
    valElev default to 0 (graceful — these are usually unverified strips
    we still want to render so the user sees the name on the map)."""
    if not val_text:
        return 0
    try:
        v = float(val_text)
    except ValueError:
        return 0
    u = uom_text.upper()
    if u == "FT":
        return int(round(v))
    if u == "M":
        return int(round(v * 3.28084))
    # Unknown unit — assume feet (the FA region is mostly ft-denominated).
    return int(round(v))


def _csv_safe(s: str) -> str:
    """Defensive escape: if the field contains a comma, double-quote it.
    None of the SA OPMX records actually have commas in txtName, but
    titles like 'CAPE TOWN, WESTERN CAPE' would otherwise break the
    parser."""
    if "," in s or '"' in s:
        return '"' + s.replace('"', '""') + '"'
    return s


def convert(opmx_path: str, out_path: str) -> int:
    if not os.path.exists(opmx_path):
        print(f"error: OPMX file not found: {opmx_path}", file=sys.stderr)
        return 1

    os.makedirs(os.path.dirname(out_path), exist_ok=True)

    # OPMX is a single huge XML tree. We stream-parse with iterparse so we
    # never hold the whole 2.97 MB in a Python DOM.
    rows: list[tuple[str, str, str, float, float, int]] = []
    skipped = 0

    context = ET.iterparse(opmx_path, events=("end",))
    ahp_uid_seen: set[str] = set()
    for _, elem in context:
        if elem.tag != "Ahp":
            continue

        # OPMX repeats an aerodrome once per <Rwy> child (the runway
        # block carries a back-reference to the AhpUid). We deduplicate
        # by AhpUid mid value and only emit the row from the FIRST
        # occurrence (which carries the facility-level metadata).
        uid_el = elem.find("AhpUid")
        if uid_el is not None:
            mid = uid_el.get("mid", "")
            if mid in ahp_uid_seen:
                elem.clear()
                continue
            if mid:
                ahp_uid_seen.add(mid)

        code_type = _text(elem.find("codeType"))
        if code_type not in ALLOWED_TYPES:
            elem.clear()
            continue

        icao = _text(elem.find("codeIcao")) or _text(uid_el.find("codeId") if uid_el is not None else None)
        if not icao:
            skipped += 1
            elem.clear()
            continue

        lat = _parse_dms(_text(elem.find("geoLat")), is_lat=True)
        lon = _parse_dms(_text(elem.find("geoLong")), is_lat=False)
        if lat is None or lon is None:
            skipped += 1
            elem.clear()
            continue

        # txtName may be repeated (alt names); the first child is canonical.
        name_el = elem.find("txtName")
        name = _text(name_el) if name_el is not None else ""
        if not name:
            # Fall back to ICAO so the row is still useful.
            name = icao

        elev = _elev_feet(_text(elem.find("valElev")), _text(elem.find("uomDistVer")))

        rows.append((icao, name, code_type, lat, lon, elev))

        elem.clear()  # release memory so iterparse stays bounded

    rows.sort(key=lambda r: r[0])  # by ICAO for stable diffs

    with open(out_path, "w", encoding="utf-8", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["ICAO", "Name", "Type", "LatDD", "LonDD", "ElevFt"])
        for icao, name, typ, lat, lon, elev in rows:
            w.writerow([_csv_safe(icao), _csv_safe(name), typ,
                        f"{lat:.6f}", f"{lon:.6f}", elev])

    print(f"wrote {len(rows)} rows to {out_path} (skipped {skipped} incomplete records)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("--opmx", default=DEFAULT_OPMX, help="OPMX input file")
    ap.add_argument("--out", default=DEFAULT_OUT, help="CSV output file")
    args = ap.parse_args()
    return convert(args.opmx, args.out)


if __name__ == "__main__":
    raise SystemExit(main())
