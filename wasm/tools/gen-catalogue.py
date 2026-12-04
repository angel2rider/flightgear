#!/usr/bin/env python3
# gen-catalogue.py -- build catalogue.json for the wasm launcher from FGAddon's
# catalog.xml.
#
# Input  (--catalog): FGAddon catalog.xml, either the b-cdn copy
#                     (https://fgaddon.b-cdn.net/Aircraft-trunk/catalog.xml)
#                     or the ibiblio one. b-cdn is the pinned copy: the
#                     mirrors drift.
# Output (--out):     catalogue.json, schema 1 (see wasm/M4-AIRCRAFT-CATALOGUE.md
#                     §5.1), plus the thumbnail files it references when
#                     --thumbs-dir is given.
#
# Standard library only. This runs in CI, where nothing may compile and the
# network is available; it also runs offline against a cached catalog.xml.
#
# Two things this script is deliberately careful about, both verified against
# the real data:
#
#   * `model` is the set-file path *inside the zip*. It cannot be derived as
#     "<dir>/<id>-set.xml": 499 of 674 entries have dir != id, and ASK13's zip
#     carries two set files. It is taken from <model>/<set-file> only when the
#     catalogue states it; otherwise it is left empty. Note: catalog.xml has
#     *zero* such direct children today, so `model` is "" for all 674 entries.
#     There is deliberately no zip-listing pass -- an earlier comment claimed
#     CI filled this in, but no such step exists. The launcher never reads
#     `model` (it is carried only for a future per-aircraft loader), so the
#     empty value is honest, not a bug. Guessing here would ship 499 broken
#     entries.
#   * `thumb` is also not derivable from `id` for the same reason; it is taken
#     verbatim from <thumbnail-path> (or synthesised from <dir>, which matches
#     every package that has one).
#
# SPDX-License-Identifier: GPL-2.0-or-later

import argparse
import gzip
import hashlib
import json
import os
import re
import sys
import time
import urllib.request
import xml.etree.ElementTree as ET

DEFAULT_BASE = "https://fgaddon.b-cdn.net/Aircraft-trunk/"
DEFAULT_CATALOG_URL = DEFAULT_BASE + "catalog.xml"
SCHEMA = 1

# Raw <status> values are free text ("0.1 Alpha", "Production", "beta", "").
# Normalise to the small enum the launcher's badge styles key off.
STATUS_MAP = {
    "alpha": "alpha",
    "beta": "beta",
    "production": "production",
    "development": "development",
    "devel": "development",
}
STATUS_RE = re.compile(r"\b(alpha|beta|production|development|devel)\b", re.I)


def normalize_status(raw):
    s = (raw or "").strip().lower()
    if not s:
        return "unknown"
    if s in STATUS_MAP:
        return STATUS_MAP[s]
    m = STATUS_RE.search(s)
    if m:
        return STATUS_MAP.get(m.group(1).lower(), "unknown")
    return "unknown"


def text_of(node, tag, default=""):
    """First child <tag> text, whitespace-stripped, or default."""
    if node is None:
        return default
    c = node.find(tag)
    if c is None or c.text is None:
        return default
    return c.text.strip()


def tags_of(node):
    out = []
    if node is None:
        return out
    for t in node.findall("tag"):
        if t.text and t.text.strip():
            out.append(t.text.strip())
    return out


def variants_of(node, parent_id):
    """Inline <variant> children -> [{id,name,variantOf}].

    A variant inherits the parent's dir/zip; `variantOf` names the aircraft it
    was declared under so the detail page can resolve the set file.
    """
    out = []
    if node is None:
        return out
    for v in node.findall("variant"):
        vid = text_of(v, "id") or text_of(v, "path") or ""
        if not vid:
            continue
        out.append({
            "id": vid,
            "name": text_of(v, "name") or vid,
            "variantOf": parent_id,
        })
    return out


def derive_thumb(directory, thumb_path):
    """Thumbnail path relative to the catalogue base.

    <thumbnail-path> is authoritative when present. Otherwise the convention is
    thumbnails/<dir>_thumbnail.jpg -- keyed by dir, not id.
    """
    tp = (thumb_path or "").strip()
    if tp:
        if tp.startswith("thumbnails/"):
            return tp
        # Some entries state just the file name.
        return "thumbnails/" + os.path.basename(tp)
    if directory:
        return "thumbnails/%s_thumbnail.jpg" % directory
    return ""


def read_catalog(path_or_url, timeout=60):
    """Bytes of the catalogue, transparently decompressed."""
    if re.match(r"^https?://", path_or_url, re.I):
        # Advertise gzip only. The CDN honours "br" too, and Python's stdlib
        # cannot decode brotli, so asking for it hands us bytes that
        # ET.fromstring rejects as "not well-formed ... line 1, column 0".
        # That failure is silent in CI (the step is best-effort), which is
        # exactly how the launcher came to be staged with no catalogue.
        req = urllib.request.Request(path_or_url, headers={
            "Accept-Encoding": "gzip",
            "User-Agent": "fg-wasm-catalogue/1",
        })
        with urllib.request.urlopen(req, timeout=timeout) as r:
            data = r.read()
            encoding = (r.headers.get("Content-Encoding") or "").lower().strip()
    else:
        with open(path_or_url, "rb") as f:
            data = f.read()
    # gzip magic; check the magic rather than trusting the header, so a cache
    # or mirror that ignores Accept-Encoding still works.
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    elif (path_or_url.lower().startswith("http") and
          encoding not in ("", "identity", "gzip")):
        # Defensive: never let an unexpected encoding reach the XML parser,
        # where it fails with an opaque "invalid token: line 1, column 0".
        raise RuntimeError(
            "server returned unsupported Content-Encoding %r; cannot decode"
            % encoding)
    return data


def parse_catalog(data, base):
    """(aircraft_list, skipped_count) from catalog.xml bytes.

    Ids are made unique here: the launcher keys selection and thumbnails on
    `id`, so two packages sharing one id would select together. Real FGAddon
    does contain such a pair (`Lockheed-P-2-Neptune` and the typo'd
    `Loockheed-P-2-Neptune` both declare id `p2v`), so this is data, not
    theory. First definition wins, mirroring gen-airports' first-wins rule;
    the dropped duplicate is counted in `skipped`.
    """
    root = ET.fromstring(data)

    # <base-url> is not always present; fall back to the caller's base.
    stated = root.findtext("base-url") or ""
    if stated.strip():
        base = stated.strip()
        if not base.endswith("/"):
            base += "/"

    aircraft = []
    skipped = 0
    seen_ids = set()
    for pkg in root.findall("package"):
        # <git-head> has no <id>; anything else without an id is unusable.
        pid = text_of(pkg, "id")
        if not pid:
            skipped += 1
            continue
        if pid in seen_ids:
            # See the docstring: the launcher keys on `id`, so a second
            # package declaring the same id must not reach the catalogue.
            skipped += 1
            continue
        seen_ids.add(pid)

        directory = text_of(pkg, "dir") or pid
        # <thumbnail> is the full path relative to <base-url>; <thumbnail-path>
        # is only the bare file name inside the aircraft dir. Prefer the former,
        # then fall back to the thumbnails/<dir>_thumbnail.jpg convention.
        thumb = derive_thumb(
            directory,
            text_of(pkg, "thumbnail") or text_of(pkg, "thumbnail-path"),
        )

        # Model path: prefer an explicit declaration, else leave it for the
        # zip-listing pass. Never synthesise it from id (see header).
        model = text_of(pkg, "model") or text_of(pkg, "set-file")

        entry = {
            "id": pid,
            "name": text_of(pkg, "name") or pid,
            "dir": directory,
            "model": model,
            "thumb": thumb,
            "thumbW": 0,
            "thumbH": 0,
            "zip": text_of(pkg, "path") or (directory + ".zip"),
            "bytes": 0,
            "md5": text_of(pkg, "md5"),
            "rev": text_of(pkg, "revision") or text_of(pkg, "rev"),
            "status": normalize_status(text_of(pkg, "status")),
            "minFg": text_of(pkg, "minimum-fg-version"),
            "tags": tags_of(pkg),
        }

        # file-size-bytes over-declares for 443/674 entries (up to -40%), so it
        # is a hint only; CI replaces it with a HEAD content-length. Keep it as
        # a fallback so the field is never zero when the catalogue states one.
        raw_bytes = text_of(pkg, "file-size-bytes")
        if raw_bytes.isdigit():
            entry["bytes"] = int(raw_bytes)

        variants = variants_of(pkg, pid)
        if variants:
            entry["variants"] = variants

        aircraft.append(entry)

    aircraft.sort(key=lambda e: (e["name"].lower() or e["id"].lower(), e["id"].lower()))
    return aircraft, skipped, base


def fetch_thumb(base, thumb_rel, dest_dir, timeout=30):
    """Download one thumbnail; returns (path, error).

    Missing thumbnails are normal (3 of 674 packages have none), so a failure is
    reported as an error string, never raised. The caller measures the image.
    """
    if not thumb_rel:
        return None, "no thumbnail declared"
    dest = os.path.join(dest_dir, os.path.basename(thumb_rel))
    if os.path.exists(dest) and os.path.getsize(dest) > 0:
        return dest, None          # already staged; dimensions measured below
    os.makedirs(dest_dir, exist_ok=True)
    url = thumb_rel if re.match(r"^https?://", thumb_rel) else base + thumb_rel
    try:
        req = urllib.request.Request(url, headers={"User-Agent": "fg-wasm-catalogue/1"})
        with urllib.request.urlopen(req, timeout=timeout) as r:
            data = r.read()
    except Exception as e:                      # noqa: BLE001 - best effort
        return None, str(e)
    if not data:
        return None, "empty response"
    with open(dest, "wb") as f:
        f.write(data)
    return dest, None


def jpeg_size(path):
    """(width, height) of a JPEG by walking its segments. 0,0 if unknown."""
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError:
        return 0, 0
    if data[:2] != b"\xff\xd8":
        return 0, 0
    i = 2
    n = len(data)
    while i + 9 < n:
        if data[i] != 0xFF:
            i += 1
            continue
        marker = data[i + 1]
        if marker in (0xD8, 0xD9):
            i += 2
            continue
        seglen = (data[i + 2] << 8) | data[i + 3]
        # SOF0..SOF15 minus DHT(C4), JPG(C8), DAC(CC) carry the dimensions.
        if 0xC0 <= marker <= 0xCF and marker not in (0xC4, 0xC8, 0xCC):
            h = (data[i + 5] << 8) | data[i + 6]
            w = (data[i + 7] << 8) | data[i + 8]
            return w, h
        i += 2 + seglen
    return 0, 0


def svg_size(path):
    """(width, height) from an SVG root, if the file is SVG."""
    try:
        with open(path, "rb") as f:
            head = f.read(2048).decode("utf-8", "replace")
    except OSError:
        return 0, 0
    m = re.search(r"<svg\b[^>]*>", head, re.S)
    if not m:
        return 0, 0
    tag = m.group(0)
    w = re.search(r'\bwidth="(\d+(?:\.\d+)?)', tag)
    h = re.search(r'\bheight="(\d+(?:\.\d+)?)', tag)
    if w and h:
        return int(float(w.group(1))), int(float(h.group(1)))
    return 0, 0


def image_size(path):
    with open(path, "rb") as f:
        magic = f.read(4)
    if magic[:2] == b"\xff\xd8":
        return jpeg_size(path)
    if magic[:4] == b"\x89PNG":
        import struct
        with open(path, "rb") as f:
            f.seek(16)
            w, h = struct.unpack(">II", f.read(8))
        return w, h
    try:
        return svg_size(path)
    except Exception:                           # noqa: BLE001
        return 0, 0


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Build catalogue.json for the wasm launcher from FGAddon's catalog.xml.")
    ap.add_argument("--catalog", default=DEFAULT_CATALOG_URL,
                    help="catalog.xml path or URL (default: %(default)s)")
    ap.add_argument("--base", default=DEFAULT_BASE,
                    help="catalogue base URL for zip/thumb URLs (default: %(default)s)")
    ap.add_argument("--out", default="catalogue.json", help="output JSON")
    ap.add_argument("--thumbs-dir", default="",
                    help="if set, download thumbnails into this directory")
    ap.add_argument("--no-thumbs", action="store_true",
                    help="skip thumbnail download even if --thumbs-dir is set")
    ap.add_argument("--limit", type=int, default=0,
                    help="process at most N aircraft (for smoke tests)")
    ap.add_argument("--selftest", action="store_true",
                    help="run built-in checks on the parsers and exit")
    args = ap.parse_args(argv)

    if args.selftest:
        return rselftest()

    data = read_catalog(args.catalog)
    try:
        aircraft, skipped, base = parse_catalog(data, args.base)
    except ET.ParseError as e:
        print("gen-catalogue: not well-formed XML: %s" % e, file=sys.stderr)
        return 1

    if args.limit > 0:
        aircraft = aircraft[:args.limit]

    thumb_dir = args.thumbs_dir
    want_thumbs = bool(thumb_dir) and not args.no_thumbs

    missing_thumbs = []
    fetched = 0
    for entry in aircraft:
        if not entry["thumb"]:
            missing_thumbs.append(entry["id"])
            continue
        if not want_thumbs:
            continue
        res_path, err = fetch_thumb(base, entry["thumb"], thumb_dir)
        if not res_path:
            missing_thumbs.append(entry["id"])
            print("gen-catalogue: no thumbnail for %s (%s)" % (entry["id"], err),
                  file=sys.stderr)
            continue
        fetched += 1
        w, h = image_size(res_path)
        if w and h:
            entry["thumbW"], entry["thumbH"] = w, h

    out = {
        "schema": SCHEMA,
        "generated": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "base": base,
        "catalogSha1": hashlib.sha1(data).hexdigest(),
        "count": len(aircraft),
        "aircraft": aircraft,
    }

    os.makedirs(os.path.dirname(os.path.abspath(args.out)) or ".", exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(out, f, separators=(",", ":"), ensure_ascii=False)
        f.write("\n")

    size = os.path.getsize(args.out)
    with open(args.out, "rb") as f:
        gz = len(gzip.compress(f.read(), 9))
    print("gen-catalogue: %d aircraft (%d variants), %d skipped"
          % (len(aircraft), sum(len(e.get("variants", ())) for e in aircraft), skipped))
    print("gen-catalogue: wrote %s (%d B, %d B gzip)" % (args.out, size, gz))
    if want_thumbs:
        print("gen-catalogue: thumbnails fetched=%d missing=%d dir=%s"
              % (fetched, len(missing_thumbs), thumb_dir))
    if missing_thumbs:
        # Not fatal: the launcher falls back to a placeholder tile.
        print("gen-catalogue: no thumbnail: %s%s"
              % (", ".join(missing_thumbs[:8]),
                 "" if len(missing_thumbs) <= 8 else " (+%d more)" % (len(missing_thumbs) - 8)),
              file=sys.stderr)
    return 0


def rselftest():
    """Check the pure functions against fixtures that mirror the real data."""
    failures = []

    def eq(actual, expected, what):
        if actual != expected:
            failures.append("%s: expected %r, got %r" % (what, expected, actual))

    eq(normalize_status("0.1 Alpha"), "alpha", "normalize_status alpha")
    eq(normalize_status("Production"), "production", "normalize_status production")
    eq(normalize_status("beta"), "beta", "normalize_status beta")
    eq(normalize_status(""), "unknown", "normalize_status empty")
    eq(normalize_status("in development"), "development", "normalize_status development")

    # dir != id must not leak into the thumbnail path.
    eq(derive_thumb("ASK13", ""), "thumbnails/ASK13_thumbnail.jpg", "derive_thumb by dir")
    eq(derive_thumb("c172r", "thumbnails/c172r_thumbnail.jpg"),
       "thumbnails/c172r_thumbnail.jpg", "derive_thumb passthrough")
    eq(derive_thumb("x", "c172r_thumbnail.jpg"),
       "thumbnails/c172r_thumbnail.jpg", "derive_thumb bare name")
    eq(derive_thumb("", ""), "", "derive_thumb empty")

    sample = b"""<?xml version="1.0"?>
<PropertyList>
  <base-url>https://example.test/Aircraft-trunk</base-url>
  <package>
    <id>c172r</id><name>Cessna 172R</name><dir>c172r</dir>
    <path>c172r.zip</path><status>Production</status>
    <minimum-fg-version>2018.2.0</minimum-fg-version>
    <file-size-bytes>102498</file-size-bytes>
    <thumbnail-path>thumbnails/c172r_thumbnail.jpg</thumbnail-path>
    <tag>ga</tag><tag>piston</tag>
    <variant><id>4cvPolice</id><name>4 CV Renault Police (YASim)</name></variant>
  </package>
  <package>
    <id>ASK13</id><name>Ask 13</name><dir>ASK13</dir><status>beta</status>
  </package>
  <package>
    <id>c172r</id><name>Duplicate 172</name><dir>c172r-dup</dir>
  </package>
  <git-head><name>head</name></git-head>
</PropertyList>"""
    aircraft, skipped, base = parse_catalog(sample, DEFAULT_BASE)
    eq(skipped, 1, "parse drops a repeated id (first definition wins)")
    eq(len(aircraft), 2, "parse keeps two aircraft")
    eq(base, "https://example.test/Aircraft-trunk/", "base-url normalised with slash")
    eq(len({e["id"] for e in aircraft}), len(aircraft),
       "parse emits unique ids (launcher keys selection on id)")
    by_id = {e["id"]: e for e in aircraft}
    eq(by_id["c172r"]["name"], "Cessna 172R",
       "parse keeps the FIRST definition of a repeated id")
    eq(by_id["c172r"]["dir"], "c172r", "parse keeps the first definition's dir")
    eq(by_id["c172r"]["status"], "production", "parse normalises status")
    eq(by_id["c172r"]["bytes"], 102498, "parse keeps file-size-bytes hint")
    eq(by_id["c172r"]["tags"], ["ga", "piston"], "parse collects tags")
    eq(by_id["c172r"]["variants"],
       [{"id": "4cvPolice", "name": "4 CV Renault Police (YASim)", "variantOf": "c172r"}],
       "parse inlines variants")
    eq(by_id["c172r"]["model"], "", "parse never invents the set-file path")
    eq(by_id["ASK13"]["thumb"], "thumbnails/ASK13_thumbnail.jpg", "parse derives thumb from dir")
    # Sorted by name: "Ask 13" < "Cessna 172R".
    eq([e["id"] for e in aircraft], ["ASK13", "c172r"], "parse sorts by name")

    if failures:
        for f in failures:
            print("SELFTEST FAIL " + f, file=sys.stderr)
        return 1
    print("GEN-CATALOGUE SELFTEST OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
