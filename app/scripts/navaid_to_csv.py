#!/usr/bin/env python3
"""navaid_to_csv.py — convert the OpenFlightMaps OFMX (XML) VOR/DME/NDB
records into a flat CSV suitable for NavaidParser::parseString.

One-off script: NOT shipped in the APK. Run only when the OFMX file is
updated; commit the resulting CSV.

Usage:
    python navaid_to_csv.py [--opmx <path>] [--out <path>]

Defaults:
    --opmx (none — caller must pass --opmx <path-to-ofmx_fa.ofmx>; the
            upstream OpenFlightMaps Southern Africa (FA) snapshot can be
            downloaded from https://openflightmaps.org and placed locally
            before running this script. The shipped
            app/src/main/assets/ZA-navaids.csv is already committed;
            this script is only needed when refreshing from a new OFMX
            snapshot.)
    --out  app/src/main/assets/ZA-navaids.csv

Output columns (header row, comma-separated):
    Ident,Name,Type,LatDD,LonDD,Frequency
where Type is one of:
    VOR, VOR-DME, DME, NDB
(FA region has no TACAN; the C++ struct reserves room for it in case
future OFMX snapshots add any.)

Coordinate convention: north-positive lat, east-positive lon (matches
the project's slippy-map math). OFMX encodes S as a hemisphere suffix
on the geoLat/geoLong element, so we strip the suffix and negate the
value for "S" (lat) — the FA region is east of Greenwich, so we never
see W-lon records.

Frequency: stored as integer kHz. VOR/DME records are in MHz with two
decimals (e.g. 116.60 -> 116600); NDB records are in kHz already
(e.g. 345 -> 345000? no, NDB kHz is plain kHz so 345 -> 345). To keep
a single int unit on the C++ side, the multiplier is decided per
record by the uomFreq element (MHZ -> *1000, KHZ -> as-is).

Deduplication: OFMX emits a separate <Dme> wrapper for every VOR-DME
pair (the Dme references the parent VorUid). We dedupe by Ident so
the same facility doesn't appear twice; the VOR row wins over the
DME row when both exist for the same Ident (VOR carries more fields
— name + freq + magvar; DME only carries ghost freq).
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
# needs to run when refreshing from a new OpenFlightMaps OFMX snapshot,
# which the caller is expected to have placed somewhere on disk and will
# pass explicitly via --opmx <path>.
DEFAULT_OPMX = None
DEFAULT_OUT = os.path.join(REPO_ROOT, "app", "src", "main", "assets", "ZA-navaids.csv")

# Source wrappers we iterate. The C++ "Type" column is derived from
# the wrapper element (Vor -> VOR, Dme -> DME when no Vor context,
# Ndb -> NDB) AND from the inner codeType element when present
# (DVOR -> VOR-DME is implied by the matching Dme row; VOR -> VOR).
WRAPPER_TAGS = ("Vor", "Dme", "Ndb")


def _parse_dms(value: str, *, is_lat: bool) -> float | None:
    """Convert an OFMX geoLat/geoLong value like '33.96472222S' to decimal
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


def _freq_khz(val_text: str, uom_text: str, wrapper: str) -> int:
    """Return frequency in kHz. OFMX uses MHZ (VOR/DME) or KHZ (NDB).
    Records missing valFreq default to 0 — we still want to render the
    marker, the frequency just shows as '0' on tap.

    OFMX typo guard: the FA snapshot has a handful of data-entry
    errors where a Vor wrapper carries uomFreq=KHZ with an
    MHz-magnitude value (e.g. ABV at 112.10 mislabelled as KHZ would
    otherwise become 112 kHz — off by 1000x). VOR/DME records are
    always in the 108-117.95 MHz aviation band, so if the wrapper is
    Vor/Dme and the value is in MHz-magnitude (>= 100) but the unit
    says KHZ, we treat it as MHz. The NDB band is 190-535 kHz, so the
    same magnitude check would over-correct; we only guard the
    VOR/DME side. (One NDB in the FA snapshot has the same kind of
    data-entry error — GAV shows 115.5 in the source — and we trust
    the source as written rather than guess.)"""
    if not val_text:
        return 0
    try:
        v = float(val_text)
    except ValueError:
        return 0
    u = uom_text.upper()
    if u == "MHZ":
        return int(round(v * 1000.0))
    if u == "KHZ":
        if wrapper in ("Vor", "Dme") and v >= 100.0:
            return int(round(v * 1000.0))  # treat as MHz
        return int(round(v))
    # Unknown unit — assume kHz (the FA NDB records are all in kHz,
    # VOR/DME are in MHz, so unknown almost certainly means kHz).
    return int(round(v))


def _csv_safe(s: str) -> str:
    """Defensive escape: if the field contains a comma, double-quote it.
    None of the SA NDB/VOR names actually have commas, but 'CAPE TOWN,
    WESTERN CAPE' would otherwise break the parser."""
    if "," in s or '"' in s:
        return '"' + s.replace('"', '""') + '"'
    return s


def _derive_type(wrapper: str, code_type: str, has_dme_pair: bool) -> str:
    """Map (wrapper element, codeType text, dme-pair flag) -> C++ Type
    column. VOR-DME is implied when the wrapper is Dme OR when a Vor
    has a matching Dme; plain VOR when wrapper is Vor and no Dme pair;
    NDB when wrapper is Ndb (codeType is unused for NDBs)."""
    if wrapper == "Ndb":
        return "NDB"
    if wrapper == "Dme":
        return "DME"
    # wrapper == "Vor"
    if has_dme_pair:
        return "VOR-DME"
    return "VOR"


def convert(opmx_path: str, out_path: str) -> int:
    if not os.path.exists(opmx_path):
        print(f"error: OFMX file not found: {opmx_path}", file=sys.stderr)
        return 1

    os.makedirs(os.path.dirname(out_path), exist_ok=True)

    # OFMX is a single huge XML tree. We stream-parse with iterparse so
    # we never hold the whole 2.97 MB in a Python DOM.
    # First pass: collect all Dme codeIds so we can mark matching VORs
    # as VOR-DME. This is bounded (30 Dmes in the FA region) so a
    # second pass is cheap; we also keep a working set of Dme mids to
    # dedupe (a VorUid's Dme pair shares the same codeId).
    dme_code_ids: set[str] = set()
    context = ET.iterparse(opmx_path, events=("end",))
    for _, elem in context:
        if elem.tag != "Dme":
            continue
        code_id = _text(elem.find(".//DmeUid/codeId"))
        if code_id:
            dme_code_ids.add(code_id)
        elem.clear()

    rows: list[tuple[str, str, str, float, float, int]] = []
    skipped = 0
    seen_idents: set[str] = set()

    context = ET.iterparse(opmx_path, events=("end",))
    for _, elem in context:
        if elem.tag not in WRAPPER_TAGS:
            continue

        # Pick the inner Uid. The wrapper tag determines which Uid
        # child to look for; Ndb uses NdbUid, Dme uses DmeUid, Vor
        # uses VorUid. We use a generic .//<Wrapper>Uid/codeId search
        # for readability.
        uid_tag = elem.tag + "Uid"
        code_id = _text(elem.find(f"{uid_tag}/codeId"))
        if not code_id:
            skipped += 1
            elem.clear()
            continue

        # Dedupe by Ident. VOR wins over DME (VOR has more fields).
        if code_id in seen_idents:
            elem.clear()
            continue
        # If this is a Dme and we already saw a Vor with the same
        # codeId, the Vor row will be emitted (we keep going). If this
        # is a Vor and we already saw a Dme, drop the Dme by not
        # marking it seen yet — we mark it seen only after we decide
        # to emit the row.
        if elem.tag == "Dme":
            # VOR will claim this codeId first. We track dme_code_ids
            # only to derive Type, not to gate emission. But: the
            # second pass iterates the file in document order, and the
            # <Vor> wrapper appears BEFORE its matching <Dme> wrapper
            # in the FA file (verified in ofmx_fa.ofmx). So when we
            # see Dme, the Vor is already in rows. We need to skip it
            # (else we get a duplicate). Since we mark seen_idents
            # when we emit a Vor, the Dme is dropped here.
            skipped += 1
            elem.clear()
            continue

        # Vor / Ndb: emit.
        lat = _parse_dms(_text(elem.find(f"{uid_tag}/geoLat")), is_lat=True)
        lon = _parse_dms(_text(elem.find(f"{uid_tag}/geoLong")), is_lat=False)
        if lat is None or lon is None:
            skipped += 1
            elem.clear()
            continue

        # txtName may be repeated (alt names); the first child is
        # canonical. The wrapper has it as a direct sibling of the
        # Uid, not nested under the Uid.
        name_el = elem.find("txtName")
        name = _text(name_el) if name_el is not None else ""
        if not name:
            # Fall back to Ident so the row is still useful.
            name = code_id

        code_type = _text(elem.find("codeType"))
        has_dme_pair = code_id in dme_code_ids
        typ = _derive_type(elem.tag, code_type, has_dme_pair)

        freq = _freq_khz(_text(elem.find("valFreq")),
                         _text(elem.find("uomFreq")), elem.tag)

        rows.append((code_id, name, typ, lat, lon, freq))
        seen_idents.add(code_id)

        elem.clear()  # release memory so iterparse stays bounded

    rows.sort(key=lambda r: r[0])  # by Ident for stable diffs

    with open(out_path, "w", encoding="utf-8", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["Ident", "Name", "Type", "LatDD", "LonDD", "Frequency"])
        for ident, name, typ, lat, lon, freq in rows:
            w.writerow([_csv_safe(ident), _csv_safe(name), typ,
                        f"{lat:.6f}", f"{lon:.6f}", freq])

    print(f"wrote {len(rows)} rows to {out_path} (skipped {skipped} "
          f"incomplete/duplicate records)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("--opmx", default=DEFAULT_OPMX, help="OFMX input file")
    ap.add_argument("--out", default=DEFAULT_OUT, help="CSV output file")
    args = ap.parse_args()
    return convert(args.opmx, args.out)


if __name__ == "__main__":
    raise SystemExit(main())
