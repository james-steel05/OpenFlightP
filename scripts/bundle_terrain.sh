#!/usr/bin/env bash
# scripts/bundle_terrain.sh — bundle 221 NASADEM HGT tiles for SA frame
#
# Idempotent: skips files already in build-cache/terrain/ or in the
# assets directory. Verifies SHA-256 against build-cache/terrain/SHA256SUMS
# when present (set SKIP_TERRAIN_VERIFY=1 to bypass).
#
# Disk requirement: ~530 MiB in build-cache/terrain/ + ~300 MiB in
# app/src/main/assets/terrain/ after bundling. Both directories are
# git-ignored.
#
# Usage: ./scripts/bundle_terrain.sh
# Env:   NASADEM_BASE_URL — override the NASADEM mirror (default below).
#        SKIP_TERRAIN_VERIFY=1 — skip SHA-256 verification.

set -euo pipefail

readonly CACHE_DIR="${BUILD_CACHE_DIR:-build-cache/terrain}"
readonly ASSET_DIR="app/src/main/assets/terrain"
readonly NASADEM_BASE_URL="${NASADEM_BASE_URL:-https://e4ftl01.cr.usgs.gov/MEASURES/NASADEM_HGT.001}"

mkdir -p "$CACHE_DIR" "$ASSET_DIR"

# Generate the 221 (lat, lon) pairs: lat in [-35, -22], lon in [16, 33]
expected_count=0
for ((lat = -35; lat <= -22; lat++)); do
    for ((lon = 16; lon <= 33; lon++)); do
        abs_lat=$((-lat))
        filename="S$(printf '%02d' $abs_lat)E$(printf '%03d' $lon).hgt"
        cache_path="$CACHE_DIR/$filename"
        asset_path="$ASSET_DIR/$filename"

        if [[ -f "$asset_path" ]]; then
            echo "skip  $filename (already in assets)"
            expected_count=$((expected_count + 1))
            continue
        fi

        if [[ ! -f "$cache_path" ]]; then
            zip_basename="nasadem_hgt_n$(printf '%02d' $abs_lat)w$(printf '%03d' $lon).zip"
            url="$NASADEM_BASE_URL/$zip_basename"
            echo "fetch $url"
            if ! curl --fail --retry 3 --retry-delay 5 --connect-timeout 30 \
                    -o "$CACHE_DIR/$zip_basename" "$url"; then
                echo "WARN: download failed for $filename - skipping" >&2
                continue
            fi
            (cd "$CACHE_DIR" && unzip -j -o "$zip_basename" "$filename" >/dev/null)
            rm -f "$CACHE_DIR/$zip_basename"
        fi

        if [[ -z "${SKIP_TERRAIN_VERIFY:-}" && -f "$CACHE_DIR/SHA256SUMS" ]]; then
            expected=$(grep "  $filename" "$CACHE_DIR/SHA256SUMS" | awk '{print $1}')
            actual=$(sha256sum "$cache_path" | awk '{print $1}')
            if [[ "$expected" != "$actual" ]]; then
                echo "WARN: SHA-256 mismatch for $filename - skipping copy" >&2
                continue
            fi
        fi

        cp "$cache_path" "$asset_path"
        expected_count=$((expected_count + 1))
    done
done

raw_bytes=$(du -sb "$ASSET_DIR" 2>/dev/null | awk '{print $1}')
echo "bundled $expected_count tiles, ${raw_bytes} bytes raw"