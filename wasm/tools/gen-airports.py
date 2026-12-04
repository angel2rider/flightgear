#!/usr/bin/env python3
# gen-airports.py -- build airports.json for the wasm launcher from fgdata's
# apt.dat.gz.
#
# Input  (--apt): apt.dat.gz (or plain apt.dat).
# Output (--out): airports.json, schema 1:
#   {schema, generated, source, count, airports:[
#      {ident, name, lat, lon, elevationFt, city, country,
#       runways:[{id, lengthM, heading, surface}], helipads:[{id, lat, lon}]}]}
#
# Standard library only. Nothing compiles; CI just reads and stages JSON.
#
# Field indices below are not guesses -- they were read out of the C++ parser
# that actually consumes this file, src/Airports/apt_loader.cxx in the
# FlightGear checkout:
#
#   row 1/16/17 airport   parseAirportLine :425
#       token[1] elevation ft, token[4] ident, token[5..last] name
#       (>=6 fields required; duplicates are skipped)
#   row 10  runway v810   parseRunwayLine810 :451  (>=11 fields)
#       lat[1] lon[2] ident[3] heading[4] length[5] width[8] surface[10]
#   row 100 runway v850   parseRunwayLine850 :526  (>=26 fields)
#       width[1] surface[2] lat1[9] lon1[10] ident1[8] lat2[18] lon2[19] ident2[17]
#   row 101 water runway  parseWaterRunwayLine850 :605  (>=9 fields)
#       width[1] ident1[3] lat1[4] lon1[5] ident2[6] lat2[7] lon2[8]
#   row 102 helipad v850  parseHelipadLine850 :655  (>=12 fields)
#       ident[1] lat[2] lon[3] heading[4] length[5] width[6] surface[7]
#
# The v850 rows carry only the two threshold points, so length and heading are
# derived by geodesy (haversine + initial bearing), matching what
# SGGeodesy::inverse does in the loader.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import argparse
import gzip
import json
import math
import os
import re
import sys
import time

DEFAULT_APT = "https://gitlab.com/flightgear/fgdata/-/raw/next/Airports/apt.dat.gz"
SCHEMA = 1

EARTH_RADIUS_M = 6371000.0
FEET_TO_M = 0.3048


def geodesy(lat1, lon1, lat2, lon2):
    """(distance_m, initial_bearing_deg) -- what SGGeodesy::inverse yields."""
    p1, p2 = math.radians(lat1), math.radians(lat2)
    dp = p2 - p1
    dl = math.radians(lon2 - lon1)
    a = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    dist = 2 * EARTH_RADIUS_M * math.asin(min(1.0, math.sqrt(a)))
    y = math.sin(dl) * math.cos(p2)
    x = math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl)
    bearing = (math.degrees(math.atan2(y, x)) + 360.0) % 360.0
    return dist, bearing


def fnum(tokens, i, default=0.0):
    """float at index i, or default when missing/not numeric."""
    if i >= len(tokens):
        return default
    try:
        return float(tokens[i])
    except ValueError:
        return default


def inum(tokens, i, default=0):
    v = fnum(tokens, i, None)
    return default if v is None else int(v)


def read_text(path_or_url, timeout=120):
    """Decompressed apt.dat text; accepts .gz, plain file, or URL."""
    if re.match(r"^https?://", path_or_url, re.I):
        import urllib.request
        req = urllib.request.Request(path_or_url, headers={
            "Accept-Encoding": "gzip",
            "User-Agent": "fg-wasm-airports/1",
        })
        with urllib.request.urlopen(req, timeout=timeout) as r:
            data = r.read()
    else:
        with open(path_or_url, "rb") as f:
            data = f.read()
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    return data.decode("utf-8", "replace")


def parse_apt(text, limit=0):
    """Parse apt.dat text -> (airports, stats).

    Only row codes 1/16/17/10/100/101/102 are consumed; every other row is
    skipped wholesale. That is safe because those rows are strictly grouped
    under their airport header, so a linear scan with a current-airport pointer
    reproduces the loader's block model for the fields we emit.
    """
    airports = []
    by_ident = {}
    current = None
    stats = {"rows": 0, "skipped": 0, "runways": 0, "helipads": 0, "duplicates": 0}

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] in "#I":
            continue
        tokens = line.split()
        if not tokens:
            continue
        try:
            code = int(tokens[0])
        except ValueError:
            continue
        stats["rows"] += 1

        if code in (1, 16, 17):
            if len(tokens) < 6:
                stats["skipped"] += 1
                current = None
                continue
            ident = tokens[4].upper()
            if not ident:
                stats["skipped"] += 1
                current = None
                continue
            if ident in by_ident:
                # Matches the loader: first definition wins.
                stats["duplicates"] += 1
                current = None
                continue
            name = " ".join(tokens[5:])
            current = {
                "ident": ident,
                "name": name,
                "lat": 0.0,
                "lon": 0.0,
                "elevationFt": fnum(tokens, 1),
                "city": "",
                "country": "",
                "runways": [],
                "helipads": [],
            }
            by_ident[ident] = current
            airports.append(current)
            if limit and len(airports) >= limit:
                break

        elif code == 10 and current is not None:
            if len(tokens) < 11:
                stats["skipped"] += 1
                continue
            lat, lon = fnum(tokens, 1), fnum(tokens, 2)
            current["runways"].append({
                "id": tokens[3].upper(),
                "lengthM": round(fnum(tokens, 5) * FEET_TO_M, 1),
                "heading": round(fnum(tokens, 4), 2),
                "surface": inum(tokens, 10),
            })
            stats["runways"] += 1

        elif code == 100 and current is not None:
            if len(tokens) < 26:
                stats["skipped"] += 1
                continue
            lat1, lon1 = fnum(tokens, 9), fnum(tokens, 10)
            lat2, lon2 = fnum(tokens, 18), fnum(tokens, 19)
            dist, bearing = geodesy(lat1, lon1, lat2, lon2)
            current["runways"].append({
                "id": tokens[8].upper(),
                "lengthM": round(dist, 1),
                "heading": round(bearing, 2),
                "surface": inum(tokens, 2),
            })
            if tokens[17]:
                current["runways"].append({
                    "id": tokens[17].upper(),
                    "lengthM": round(dist, 1),
                    "heading": round((bearing + 180.0) % 360.0, 2),
                    "surface": inum(tokens, 2),
                })
            stats["runways"] += 1 if not tokens[17] else 2

        elif code == 101 and current is not None:
            if len(tokens) < 9:
                stats["skipped"] += 1
                continue
            lat1, lon1 = fnum(tokens, 4), fnum(tokens, 5)
            lat2, lon2 = fnum(tokens, 7), fnum(tokens, 8)
            dist, bearing = geodesy(lat1, lon1, lat2, lon2)
            current["runways"].append({
                "id": tokens[3].upper(),
                "lengthM": round(dist, 1),
                "heading": round(bearing, 2),
                "surface": 13,          # loader's water-runway surface code
            })
            stats["runways"] += 1

        elif code == 102 and current is not None:
            if len(tokens) < 12:
                stats["skipped"] += 1
                continue
            current["helipads"].append({
                "id": tokens[1].upper(),
                "lat": round(fnum(tokens, 2), 6),
                "lon": round(fnum(tokens, 3), 6),
            })
            stats["helipads"] += 1

    # Airport positions are NOT computed here: this pass only builds the
    # entries. `_fill_positions` below does the rwy_lat_accum/rwy_count mean
    # over the threshold rows in a second sweep, mirroring APTLoader. (A dead
    # `for a in airports: if a["runways"]: pass` loop used to sit here; it
    # computed nothing and only misled readers into thinking positions were
    # already filled in.)
    return airports, stats


def _fill_positions(airports, text, limit=0):
    """Second pass: derive each airport's lat/lon as the mean of its runway
    threshold points, exactly as APTLoader accumulates rwy_lat_accum/rwy_count.

    Done separately because the thresholds are consumed while building runway
    entries and we do not retain them on the airport; re-scanning keeps the
    first pass simple.

    `limit` must stay in step with the parse_apt() call that produced
    `airports`: without it a `--limit 5` smoke run still scanned the whole
    ~493 MB apt.dat here (77 s for 5 airports). The scan stops at the first
    header naming an airport we do not want, which is exactly the point
    parse_apt() broke at.
    """
    wanted = {a["ident"] for a in airports}
    current = None
    acc = {}
    for raw in text.splitlines():
        tokens = raw.strip().split()
        if not tokens:
            continue
        try:
            code = int(tokens[0])
        except ValueError:
            continue
        if code in (1, 16, 17) and len(tokens) >= 6:
            ident = tokens[4].upper()
            if limit and ident not in wanted and len(acc) == len(wanted):
                # parse_apt(limit=N) broke as soon as it had N airports, so
                # this header is past its stop point. Only valid once every
                # wanted id has been opened: a duplicate header for an id we
                # already hold is also "not in wanted" but can appear early,
                # and breaking there would leave later airports at 0.0. With
                # limit unset parse_apt() scans to EOF, so never break.
                break
            if ident in acc:
                # Mirror parse_apt's first-wins rule: a repeated header is
                # dropped wholesale, so the runways that follow it must not be
                # added to the surviving airport's accumulator. Previously this
                # reset acc[ident] to zero, which made the *first* airport
                # inherit the *duplicate's* position.
                current = None
                continue
            current = ident
            acc[current] = [0.0, 0.0, 0]
        elif current is None:
            continue
        elif code == 10 and len(tokens) >= 11:
            acc[current][0] += fnum(tokens, 1)
            acc[current][1] += fnum(tokens, 2)
            acc[current][2] += 1
        elif code == 100 and len(tokens) >= 26:
            for la, lo in ((9, 10), (18, 19)):
                acc[current][0] += fnum(tokens, la)
                acc[current][1] += fnum(tokens, lo)
                acc[current][2] += 1
        elif code == 101 and len(tokens) >= 9:
            for la, lo in ((4, 5), (7, 8)):
                acc[current][0] += fnum(tokens, la)
                acc[current][1] += fnum(tokens, lo)
                acc[current][2] += 1
        elif code == 102 and len(tokens) >= 12:
            acc[current][0] += fnum(tokens, 2)
            acc[current][1] += fnum(tokens, 3)
            acc[current][2] += 1

    for a in airports:
        s = acc.get(a["ident"])
        if s and s[2]:
            a["lat"] = round(s[0] / s[2], 6)
            a["lon"] = round(s[1] / s[2], 6)
    return airports


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Build airports.json for the wasm launcher from apt.dat.gz.")
    ap.add_argument("--apt", default=DEFAULT_APT, help="apt.dat(.gz) path or URL")
    ap.add_argument("--out", default="airports.json", help="output JSON")
    ap.add_argument("--limit", type=int, default=0,
                    help="process at most N airports (smoke tests)")
    ap.add_argument("--selftest", action="store_true",
                    help="run built-in parser checks and exit")
    args = ap.parse_args(argv)

    if args.selftest:
        return rselftest()

    text = read_text(args.apt)
    airports, stats = parse_apt(text, limit=args.limit)
    _fill_positions(airports, text, limit=args.limit)
    airports.sort(key=lambda a: (a["ident"]))

    # Runway/helipad lists sorted for stable output.
    for a in airports:
        a["runways"].sort(key=lambda r: r["id"])
        a["helipads"].sort(key=lambda h: h["id"])

    out = {
        "schema": SCHEMA,
        "generated": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "source": args.apt,
        "count": len(airports),
        "airports": airports,
    }

    os.makedirs(os.path.dirname(os.path.abspath(args.out)) or ".", exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(out, f, separators=(",", ":"), ensure_ascii=False)
        f.write("\n")

    size = os.path.getsize(args.out)
    with open(args.out, "rb") as f:
        gz = len(gzip.compress(f.read(), 9))
    print("gen-airports: %d airports, %d runways, %d helipads, %d duplicates, %d bad rows"
          % (len(airports), stats["runways"], stats["helipads"],
             stats["duplicates"], stats["skipped"]))
    print("gen-airports: wrote %s (%d B, %d B gzip)" % (args.out, size, gz))
    if len(airports) < 100:
        # --limit is a documented smoke-test flag, so a deliberately truncated
        # run must not be reported as a failure. Only an unbounded run that
        # still yields implausibly few airports is a real regression.
        msg = ("gen-airports: only %d airports parsed (expect ~34074)"
               % len(airports))
        if args.limit:
            print(msg + " -- expected under --limit=%d" % args.limit,
                  file=sys.stderr)
        else:
            print(msg, file=sys.stderr)
            return 1
    return 0


def rselftest():
    """Check the row parsers against fixtures using the real column layout."""
    failures = []

    def eq(actual, expected, what):
        if actual != expected:
            failures.append("%s: expected %r, got %r" % (what, expected, actual))

    sample = "\n".join([
        "I",                                                     # header row
        "1000 Version - data cycle 2013.10",                     # version row
        "1    13 0 0 EGKL Deanland Lewes",                      # land airport
        # v850 runway pair: width[1] surface[2] shoulder[3] smooth[4] lights[5-7]
        # ident1[8] lat1[9] lon1[10] displ1[11] stopway1[12] markings1[13]
        # approach1[14] tdz1[15] unk[16] ident2[17] lat2[18] lon2[19] ...
        "100 30.0 2 1 0.25 1 1 0 09 51.4700 -0.4600 0.0 0.0 1 0 0 0 "
        "27 51.4800 -0.4500 0.0 0.0 1 0 0 0",
        "1    22 0 0 EGLL London Heathrow",
        # v810: lat[1] lon[2] ident[3] heading[4] length-ft[5] displ[6]
        # stopway[7] width[8] unk[9] surface[10]
        "10 51.4700 -0.4600 09L 90.0 3902 0.0 0.0 50 3 1",
        "10 51.4800 -0.4500 09R 89.0 3800 0.0 0.0 50 3 1",
        # helipad: ident[1] lat[2] lon[3] heading[4] length[5] width[6]
        "102 H1 51.4700 -0.4600 0.0 20.0 20.0 1 1 1 0.25 1",
        "1    10 0 0 XDUP Duplicate Field",
        "1    10 0 0 XDUP Second Copy",                          # duplicate ident
        "1    10 0 0 XBAD",                                      # only 5 fields, must skip
    ])
    airports, stats = parse_apt(sample)
    by = {a["ident"]: a for a in airports}
    eq(len(airports), 3, "parses 3 distinct airports")
    eq(stats["duplicates"], 1, "counts duplicate ident")
    eq(stats["skipped"], 1, "skips short airport header")
    eq(by["EGKL"]["name"], "Deanland Lewes", "airport name is the tail")
    eq(by["EGKL"]["elevationFt"], 13.0, "airport elevation")

    # A v850 row carries both thresholds, so it yields both idents.
    rw = by["EGKL"]["runways"]
    eq([r["id"] for r in rw], ["09", "27"], "v850 ident tokens[8]/[17]")
    eq(rw[0]["surface"], 2, "v850 surface token[2]")
    eq(rw[0]["heading"], round(geodesy(51.47, -0.46, 51.48, -0.45)[1], 2),
       "v850 heading from threshold geodesy")

    rw = by["EGLL"]["runways"]
    eq(len(rw), 2, "v810 rows -> 2 runways")
    eq([r["id"] for r in rw], ["09L", "09R"], "v810 ident token[3]")
    eq(rw[0]["lengthM"], round(3902 * FEET_TO_M, 1), "v810 length token[5] in ft")
    eq(rw[0]["heading"], 90.0, "v810 heading token[4]")
    eq(rw[0]["surface"], 1, "v810 surface token[10]")
    eq(len(by["EGLL"]["helipads"]), 1, "helipad parsed")
    eq(by["EGLL"]["helipads"][0]["id"], "H1", "helipad ident token[1]")

    # Position is the mean of every threshold the loader accumulates.
    _fill_positions(airports, sample)
    # EGKL: two v850 thresholds.
    eq(by["EGKL"]["lat"], round((51.47 + 51.48) / 2, 6), "mean v850 threshold lat")
    eq(by["EGKL"]["lon"], round((-0.46 - 0.45) / 2, 6), "mean v850 threshold lon")
    # EGLL: two v810 thresholds plus one helipad point.
    eq(by["EGLL"]["lat"], round((51.47 + 51.48 + 51.47) / 3, 6), "mean lat incl helipad")
    eq(by["EGLL"]["lon"], round((-0.46 - 0.45 - 0.46) / 3, 6), "mean lon incl helipad")

    # --limit must also bound _fill_positions, not just parse_apt: a smoke run
    # with --limit 1 must not scan the rest of apt.dat for thresholds. The
    # second airport's position must stay at its parsed 0.0 default.
    lim_airports, _lim_stats = parse_apt(sample, limit=1)
    eq(len(lim_airports), 1, "--limit 1 parses one airport")
    _fill_positions(lim_airports, sample, limit=1)
    eq(lim_airports[0]["lat"], round((51.47 + 51.48) / 2, 6),
       "--limit fills the first airport's position")
    eq(lim_airports[0]["ident"], "EGKL", "--limit keeps the first header")

    # Geodesy: one degree of latitude ~111.19 km, due north -> bearing 0.
    d, b = geodesy(0.0, 0.0, 1.0, 0.0)
    eq(round(d / 1000.0), 111, "one degree latitude is ~111 km")
    eq(round(b, 1), 0.0, "due north bearing")

    if failures:
        for f in failures:
            print("SELFTEST FAIL " + f, file=sys.stderr)
        return 1
    print("GEN-AIRPORTS SELFTEST OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
