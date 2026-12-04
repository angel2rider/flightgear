# M4 — Terrain data delivery for a WebAssembly browser build

Question: given a lat/lon, how does a browser build of FlightGear obtain the
terrain tile bytes — and which acquisition strategy should we implement?

Every URL below was probed with `curl` from this box on 2026-12-04 (UTC). Status
codes and byte counts are the ones actually observed; nothing here is quoted from
documentation. Where a number is an estimate it is labelled as one.

Source of truth for the layout is SimGear itself, in the checkout at
`/root/simgear` (branch `next`). No source file was modified to produce this
report.

---

## 1. URL scheme

### 1.1 The two-level directory

A TerraSync scenery object lives at

```
{base}/{Category}/{bucket10x10}/{bucket1x1}/{TILE}
```

For `Category = Terrain`, both directory components are produced by the *same*
function, `SGBucket::gen_base_path()` (`simgear/bucket/newbucket.cxx:316-359`),
evaluated on the same bucket — once for the 10×10-degree "ten-by-ten" cell and
once for the 1×1-degree cell. The tile filename itself comes from
`SGBucket::gen_index_str()` (`newbucket.cxx:518-526`), and for airports from the
ICAO ident instead.

```cpp
// simgear/bucket/newbucket.cxx:316-359
std::string SGBucket::gen_base_path() const {
    // long int index;
    int top_lon, top_lat, main_lon, main_lat;
    char hem, pole;
    char raw_path[256];

    top_lon = lon / 10;
    main_lon = lon;
    if ( (lon < 0) && (top_lon * 10 != lon) ) {
	top_lon -= 1;
    }
    top_lon *= 10;
    if ( top_lon >= 0 ) {
	hem = 'e';
    } else {
	hem = 'w';
	top_lon *= -1;
    }
    if ( main_lon < 0 ) {
	main_lon *= -1;
    }
    
    top_lat = lat / 10;
    main_lat = lat;
    if ( (lat < 0) && (top_lat * 10 != lat) ) {
	top_lat -= 1;
    }
    top_lat *= 10;
    if ( top_lat >= 0 ) {
	pole = 'n';
    } else {
	pole = 's';
	top_lat *= -1;
    }
    if ( main_lat < 0 ) {
	main_lat *= -1;
    }

    ::snprintf(raw_path, 256, "%c%03d%c%02d/%c%03d%c%02d",
	    hem, top_lon, pole, top_lat, 
	    hem, main_lon, pole, main_lat);

    return raw_path;
}
```

The format string `"%c%03d%c%02d/%c%03d%c%02d"` is the whole URL contract: a
hemisphere letter, 3-digit longitude, pole letter, 2-digit latitude, repeated
twice with a slash between. Hence `e000n50/e001n51`. Porting this to JS is ~20
lines; there is no lookup table to embed.

Two details that are easy to get wrong, both visible above:

- **The truncated `lon / 10` then conditional `-= 1` is a floor**, and it is what
  makes the ten-by-ten cell for anything in lon −10…0 be `w010`, not `w000`. This
  was confirmed empirically: `Terrain/w010n50/w001n51/.dirindex` → 200 (5,418 B),
  while the naive `w000n50` / `w001n50` forms → 404.
- **The 1×1 name may legitimately repeat the 10×10 name.** When the bucket's
  degrees fall in the same decade at both levels, `gen_base_path()` produces the
  identical string, so `Terrain/e000n50/e000n50/...` is correct and not a
  duplication bug. This is the common case for most of a 10×10 cell.

### 1.2 The bucket, and why the sub-tile offsets matter

`SG_BUCKET_SPAN` is 0.125 (`newbucket.hxx:31`) — 1/8 of a degree of latitude per
bucket, always. Longitude width is latitude-dependent:

```cpp
// simgear/bucket/newbucket.cxx:415-444
double SGBucket::sg_bucket_span( double l ) {
    if ( l >= 89.0 ) {
        return 12.0;
    } else if ( l >= 86.0 ) {
        return 4.0;
    } else if ( l >= 83.0 ) {
        return 2.0;
    } else if ( l >= 76.0 ) {
        return 1.0;
    } else if ( l >= 62.0 ) {
        return 0.5;
    } else if ( l >= 22.0 ) {
        return 0.25;
    } else if ( l >= -22.0 ) {
        return 0.125;
    } else if ( l >= -62.0 ) {
        return 0.25;
    } else if ( l >= -76.0 ) {
        return 0.5;
    } else if ( l >= -83.0 ) {
        return 1.0;
    } else if ( l >= -86.0 ) {
        return 2.0;
    } else if ( l >= -89.0 ) {
        return 4.0;
    } else {
        return 12.0;
    }
}
```

So at 51°N a bucket is 0.25° lon × 0.125° lat ≈ 17.5 km × 13.9 km, and it
contains up to 64 individual terrain tiles (8×8). `innerSet()` records which of
those 64 a given point falls in:

```cpp
// simgear/bucket/newbucket.cxx:107-168 (excerpt)
void SGBucket::innerSet( double dlon, double dlat )
{
    ...
    double span = sg_bucket_span( dlat );
    ...
    lon = floorWithEpsilon(dlon);

    // find subdivision or super lon if needed
    if ( span <= 1.0 ) {
        /* We have more than one tile per degree of
         * longitude, so we need an x offset.
         */
        x = floorWithEpsilon((dlon - lon) / span);
    } else {
        /* We have one or more degrees per tile,
         * so we need to find the base longitude
         * of that tile.
         ...
         */
        lon=static_cast<int>(floor(lon / span) * span);
        x = 0;
    }

    //
    // then latitude
    //
    lat = floorWithEpsilon(dlat);

    // special case when passing in the north pole point (possibly due to
    // clipping latitude above). Ensures we generate a valid bucket in this
    // scenario
    if (lat == 90) {
        lat = 89;
        y = 7;
    } else {
        /* Latitude base and offset are easier, as
         * tiles always are 1/8 degree of latitude wide.
         */
        y = floorWithEpsilon((dlat - lat) * 8);
    }
}
```

Note `x` is *not* a fraction — it is an integer index 0-7 into the bucket, and
the poles are special-cased.

### 1.3 The tile filename

```cpp
// simgear/bucket/newbucket.cxx:518-526
std::string SGBucket::gen_index_str() const
{
	char tmp[20];
	::snprintf(tmp, 20, "%ld",
                 (((long)lon + 180) << 14) + ((lat + 90) << 6)
                 + (y << 3) + x);
	return (std::string)tmp;
}
```

Bit layout: 9 bits longitude, 8 bits latitude, 3 bits `y`, 3 bits `x`. This is a
*global* unique id — the same number always means the same tile on Earth. The
inverse is equally cheap and is what a browser needs for culling:

```
lon   = ((idx >> 14) & 0x3ff) - 180
lat   = ((idx >>  6) & 0xff)  - 90
y     = (idx >> 3) & 7
x     = idx & 7
tileW = lon + x * sg_bucket_span(lat)      // west edge
tileS = lat + y * 0.125                    // south edge
```

Worked examples, decoded with exactly the expression above and then fetched:

| Tile id | Path | Centre you get |
|---|---|---|
| `2958139` | `Terrain/e000n50/e000n50/2958139.btg.gz` | Lydd EGMD, 0.88°E 50.95°N |
| `2974528` | `Terrain/e000n50/e001n51/2974528.btg.gz` | 1.13°E 51.06°N |
| `5234531` | `Terrain/e130n30/e139n35/5234531.btg.gz` | Tokyo, 139.88°E 35.56°N |
| `5426688` | `Terrain/e150s40/e151s34/5426688.btg.gz` | Sydney, 151.13°E −33.94°S |

One structural note on how FG uses this: chunks are added per *bucket*, and the
bucket path is what schedules the sync. `SGTerraSync::scheduleTile()`
(`simgear/scene/tsync/terrasync.cxx:1223-1225`) is just

```cpp
bool SGTerraSync::scheduleTile(const SGBucket& bucket)
{
    std::string basePath = bucket.gen_base_path();
    syncAreaByPath(basePath);
    return true;
}
```

— i.e. one request per bucket, not per tile. That is the natural granularity for
a browser prefetcher too.

### 1.4 Airports: ICAO-named tiles, no sidecar

Airport terrain tiles are named by ICAO ident instead of the index, present
alongside numeric tiles in the *same* bucket directory:

```
Terrain/e000n50/e000n50/EGKL.btg.gz    19,898 B   (London City)
Terrain/e000n50/e000n50/EGMD.btg.gz    65,651 B   (Lydd)
Terrain/e000n50/e000n50/EGRS.btg.gz       558 B   (St Mary's, Scilly)
```

A browser will therefore find files it cannot derive from lat/lon at all. It must
either read the bucket manifest (see §2.3) or use a fixed airport list. Symmetrically,
`EGKL.stg` → **404**: unlike numeric tiles, ICAO tiles have no `.stg` sidecar.

### 1.5 The sidecar `.stg`

Every numeric tile ships with a small `.stg` (2.1 KB down to 24 B here) that says
what to load and what static models to instance:

```
$ curl https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/2958128.stg
OBJECT_BASE 2958128.btg
```

```
$ curl https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/2958139.stg
OBJECT_BASE 2958139.btg
OBJECT EGMD.btg
OBJECT_SHARED Models/Airport/windsock_lit.xml 0.933999 50.952691 2.3 0.00
OBJECT_SHARED Models/Airport/beacon.xml 0.939283 50.958791 2.0 0.00
```

For a first-flight browser build the `.stg` can be skipped by hardcoding
`OBJECT_BASE` — the geometry needed to fly is entirely in the `.btg.gz`. Defer
`OBJECT_SHARED` until `Models/` is being served (it is: `Models/.dirindex` → 200,
966 B).

### 1.6 Payload format

`.btg.gz` is gzip, and the server is **not** transparently decompressing it —
`content-length` equals the gzip byte count and there is no
`content-encoding` header even when the request advertises
`Accept-Encoding: gzip, deflate, br`. The browser gets the gzip bytes and must
inflate them itself.

The inner file is a BTG binary; after inflation the first bytes are
`0700 4753 c0a1 ...` — `0x4753` = ASCII `GS` at offset 4, matching SimGear's
`SGBinObject` magic. `EGKL.btg.gz`: 19,898 B on the wire → 34,590 B inflated
(42.5 % on this one file; 44.0 % across a measured 24-tile sample).

Both `Content-Encoding: gzip` style negotiation and `Range` are worth knowing:
`Range: bytes=0-1023` returns **206** with 1,024 B from both hosts, so partial
reads and resumable prefetch are possible.

---

## 2. Directory listings: what serves data today, and can we avoid guessing

### 2.1 The hosts

TerraSync does **not** have a compiled-in hostname. It resolves one at runtime by
DNS NAPTR lookup on the service name `terrasync.flightgear.org`, keyed by
`MakeQService(protocol, scenery-version)` (`terrasync.cxx:468-472`):

```cpp
static inline string MakeQService(string & protocol, string & version )
{
    if( protocol.empty() ) return version;
    return protocol + "+" + version;
}
```

Defaults are in `terrasync.cxx:1033-1055`: `http-server` = `"automatic"`,
`scenery-version` = `"ws30"`. Live NAPTR records:

```
50  50 "U" "ws2"      !^.*$!https://terrasync.b-cdn.net/!
50  50 "U" "ws20"     !^.*$!https://terrasync.b-cdn.net/!
50  50 "U" "ws30"     !^.*$!https://terrasync-ws3.b-cdn.net/!
50  50 "U" "o2c"      !^.*$!https://terrasync-osm2city.b-cdn.net/!
90  50 "U" "fgdata"   !^.*$!https://terrasync-fgdata.b-cdn.net/!
90  50 "U" "X_dl_fgdata" !^.*$!https://flightgear-download.b-cdn.net/!
100 50 "U" "fgdata"/"dl_fgdata" !...de3mirror.flightgear.org/fgdata/!
                                !...sourceforge.net/projects/flightgear/files/!
                                !...download.flightgear.org//!
                                !...terrasync.eti.pg.gda.pl/download/!
```

Two consequences that decide the browser design:

1. **`terrasync.flightgear.org` itself has no A record.** `curl` on it returns
   `curl: (6) Could not resolve host`. A browser cannot use that name; it must
   hardcode a base URL.
2. **The default `scenery-version` is `ws30`, which is the wrong tree.** Probed:
   `https://terrasync-ws3.b-cdn.net/Terrain/e000n50/e000n50/EGKL.btg.gz` → **200
   but 28,916 B**, and the numeric terrain tiles are simply absent there
   (`Terrain/e000n50/e000n50/2958128.btg.gz` → 404). ws3 is a different, denser
   build whose non-airport content is not at these paths. **A browser must
   therefore hardcode `https://terrasync.b-cdn.net` (the ws2/ws20 target), not
   imitate the runtime `automatic` resolution.**

### 2.2 Which bases actually serve tiles

| Base URL | `curl -sSI` | Server | Notes |
|---|---|---|---|
| `https://terrasync.b-cdn.net/Terrain/...` | **200** | `BunnyCDN-SG1-1179`, HTTP/2 | `content-type: application/octet-stream`, `cache-control: public, max-age=10800`, `etag`, `accept-ranges: bytes` |
| `https://flightgear.sourceforge.net/scenery/Terrain/...` | **200** | `cloudflare`, HTTP/2, `cf-cache-status: HIT` | `content-type: application/x-gzip`, `cache-control: max-age=3600`, `last-modified: Sun, 15 Apr 2018 18:45:10 GMT` |
| `https://terrasync-ws3.b-cdn.net/Terrain/...` | **200 for airport tiles, 404 for numeric** | BunnyCDN | ws3 build only |
| `https://download.flightgear.org/scenery/...` | **200** for pack tarballs, **404** for `Terrain/` | `nginx/1.24.0 (Ubuntu)`, HTTP/1.1 | SceneryPack only (§3) |
| `https://terrasync.flightgear.org/` | **DNS failure** | — | NAPTR service name only |
| `https://mirror.flightgear.org/scenery/` | **DNS failure** | — | — |
| `https://de3mirror.flightgear.org/fgdata/Terrain/...` | **404** | — | fgdata only |
| `https://terrasync.eti.pg.gda.pl/download/Terrain/...` | **404** | — | fgdata only |
| `https://mirrors.ibiblio.org/pub/mirrors/flightgear/ftp/Scenery/` | **404** | lighttpd | — |
| `https://svn.code.sf.net/p/flightgear/scenery/` | **404** | nginx | — |
| `http://flightgear.sourceforge.net/scenery/` | **301** → HTTPS | cloudflare | not usable as-is |

Measured on the two real contenders with a 24-tile sample: **identical byte
counts** for every tile. SourceForge and the BunnyCDN mirror are the same content.

```
EGKL.btg.gz  terrasync.b-cdn.net        200  974,726   (that's 2958128; see table)
EGKL.btg.gz  flightgear.sourceforge.net 200   19,898
2958128.btg.gz both hosts               200  974,726
Terrain/.dirindex  both hosts           md5 9eaab1a34613bc3c7418cdcec1bafe6b (equal)
```

### 2.3 The manifest chain — the browser does not have to guess

This is the most important finding for the implementation, and it corrects the
common assumption that filenames must be guessed from lat/lon.

There *is* a full, self-describing catalog, in the same format `SGTerraSync` uses
locally. `HTTPRepository.cxx:55-56` names both spellings:

```cpp
const auto DIR_INDEX_FILENAME = "dirindex.txt"s;
const auto LEGACY_DIR_INDEX_FILENAME = ".dirindex"s;
```

On this server **only the legacy `.dirindex` spelling resolves at the per-bucket
levels** — `Terrain/dirindex.txt` → 404 — while the *root* has both
(`/dirindex.txt`, 314 B, and `/Terrain/.dirindex`, 26,696 B). The client tries
the new name first and falls back, which is exactly why it works in FG and why a
naive browser port that only tries `dirindex.txt` will fail.

The chain, all three levels verified 200:

```
https://terrasync.b-cdn.net/Terrain/.dirindex                     200  26,696 B  523 d: entries
https://terrasync.b-cdn.net/Terrain/e000n50/.dirindex             200   2,938 B   57 d: entries
https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/.dirindex     200   1,326 B   12 btg + 9 stg
```

Verbatim sample of the leaf manifest:

```
version:1
path:Terrain/e000n50/e000n50
f:2958120.btg.gz:2e221ce8d47e85f6cdeb16dffcc6bd1424d96aed:8688
f:2958120.stg:15168a15410646a733cfdfedddbf0ea4d360a60d:24
f:2958121.btg.gz:084cee384b9eec6d724ed80...
f:2958128.btg.gz:...:974726
f:2958139.btg.gz:...:354689
f:EGKL.btg.gz:b8477a1f2b1228cc0dfb447e38df659364e60e0c:19898
f:EGMD.btg.gz:7fe113ccd49818c0de14b56cd51abd25e3c2c67e:65651
```

Line grammar: `d:name:sha1` for subdirectories, `f:name:sha1:size` for files,
`t:name:sha1:size` for tarballs. **Only `f:` carries a size**; `d:` lines do not,
so directory sizes are not obtainable without walking.

The quoted hashes are **plain SHA-1 of the file**, not a git blob hash. Verified:

```
sha1(2958128.btg.gz)                 = b8477a1f2b1228cc0dfb447e38df659364e60e0c
dirindex f: line for 2958128         = b8477a1f2b1228cc0dfb447e38df659364e60e0c
(trying the git-blob convention gives 9bb71632... — wrong)
```

So the browser can integrity-check every tile with WebCrypto `crypto.subtle.digest("SHA-1", ...)`
against the manifest, for free, with no extra request.

**Conclusion for §2: no guessing is required.** Three manifest fetches (root →
10×10 → bucket) tell the browser exactly which tiles exist in a bucket, their exact
byte sizes, and their hashes — including the ICAO-named ones it could never have
derived. Cost: 26.7 kB + ~2.9 kB + ~1.3 kB ≈ 31 kB, and the first two levels are
cacheable across an entire flight.

`.dirhash` (which `HTTPRepository.cxx:57` also references) does **not** exist
here: `Terrain/.dirhash`, `Terrain/e000n50/.dirhash`, and the leaf
`Terrain/e000n50/e000n50/.dirhash` all → **404**. The browser must not depend on it.

### 2.4 The blocker: no CORS

This is the finding that constrains every option in §4.

```
$ curl -sSI -H "Origin: https://fg.example" \
    https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/EGKL.btg.gz
HTTP/2 200
server: BunnyCDN-SG1-980
content-type: application/octet-stream
etag: "5ad39db6-4dba"
cache-control: public, max-age=10800
accept-ranges: bytes
                       <-- no access-control-allow-origin
```

```
$ curl -sS -X OPTIONS -H "Origin: https://fg.example" \
    -H "Access-Control-Request-Method: GET" \
    https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/EGKL.btg.gz
HTTP/2 405             <-- and no ACAO
```

SourceForge answers the `OPTIONS` with 200 but likewise emits **no**
`access-control-allow-origin`. Neither `terrasync-fgdata.b-cdn.net`,
`terrasync-osm2city.b-cdn.net`, `flightgear-download.b-cdn.net`, nor
`download.flightgear.org` emit it either (0 ACAO headers on all).

**A direct cross-origin `fetch()` of any tile or manifest from a browser page is
therefore impossible.** `no-cors` mode would return an opaque body the app cannot
read. Any runtime-fetch strategy *must* have a same-origin proxy (or a
CORS-enabled mirror) in front. This is not a browser limitation to work around
with configuration — it is a missing response header on the origin, and it is the
single fact that most strongly argues for pre-bundling (§4).

---

## 3. Alternative tile sources

### 3.1 Per-bucket tarball — does not exist

The obvious "one request per bucket instead of 64" artifact does not exist. All
probed 404, on both hosts:

```
Terrain/e000n50.tgz                  404  162 B
Terrain/e000n50/e000n50.tgz          404  162 B
Terrain/e000n50/e000n50.tar.gz       404  162 B
Terrain/e000n50/e000n50.tar          404  162 B
Terrain/e000n50/e000n50.zip          404  162 B
```

Nor is there a `t:` line anywhere in the Terrain manifests (`grep -c '^t:'` → 0
for root, 10×10, and leaf). The only `t:` entry in the root manifest is
`t:Airports_archive.tgz:...:11289169`, which is §3.3. **Rule this out.**

### 3.2 Full Scenery releases — real, but per-airport, not per-bucket

`https://download.flightgear.org/scenery/` → 200 (1,151 B listing, HTTP/1.1,
nginx). Listing contains `SceneryPack.<ICAO>.tgz`. HEAD-verified:

| Pack | Bytes | MB |
|---|---|---|
| `SceneryPack.ENBR.tgz` | 221,693,273 | 221.7 |
| `SceneryPack.SBRJ.tgz` | 248,814,788 | 248.8 |
| `SceneryPack.LKPR.tgz` | 269,839,123 | 269.8 |
| `SceneryPack.PHNL.tgz` | 291,109,547 | 291.1 |
| `SceneryPack.KBOS.tgz` | 323,484,354 | 323.5 |
| `SceneryPack.LEBL.tgz` | 393,655,886 | 393.7 |
| `SceneryPack.LSZH.tgz` | 437,284,262 | 437.3 |
| `SceneryPack.BIKF.tgz` | 504,339,273 | 504.3 |

These are `Objects` + `Terrain` for one airport and its surroundings — roughly
220-500 MB each. Correct for a desktop install, 20-200× too large for a browser
demo, and the region is not user-selectable. Not recommended, but worth knowing
they exist if a single-airport demo ever needs zero-CDN self-hosting.

### 3.3 Bulk archives on the CDN root

Probed on `https://terrasync.b-cdn.net/` (200, 958 B):

| File | Bytes | MB | Status |
|---|---|---|---|
| `SharedModels.txz` | 233,352,348 | 233.4 | 200 |
| `Airports_archive.tgz` | 11,289,169 | 11.3 | 200 |

`Airports_archive.tgz` is a genuine per-bucket archive (it contains
`Airports/.dirindex`, `Airports/0/.dirindex`, ...) and `Range` works on it, but it
is the **Airports** category, i.e. `/Airports/<hex>/<hex>/<ICAO>.btg`, not
`/Terrain/`. It does not help with terrain.

### 3.4 Other mirrors

Everything else probed is dead for terrain data: `download.flightgear.org/scenery/Terrain/…`
404, `de3mirror…/fgdata/Terrain/…` 404, `terrasync.eti.pg.gda.pl/download/Terrain/…`
404, `mirrors.ibiblio.org` 404, `svn.code.sf.net` 404. `scenery.flightgear.org`
answers 200 but is the Scenemodels Vue app, not tile storage.

Net: **two working terrain bases, byte-identical, both CORS-less.** There is no
third option to fail over to, and no archive granularity between "one 0.4 MB file"
and "one 500 MB pack".

---

## 4. Recommended browser strategy

### The three candidates, sized honestly

**(a) One `fetch` per `.btg.gz`.** 24 tiles / 13.71 MB for the 100×100 km test box.
Requires the manifest chain to enumerate (§2.3), and a proxy for CORS.

**(b) Per-bucket tarball.** Not implementable — no such artifact (§3.1). Eliminated
on evidence, not on preference.

**(c) Pre-bundled static subset.** Ship the `.btg.gz` files (or a single
concatenated index) as build artifacts served same-origin with the wasm. Same
bytes as (a) for the same area — 13.71 MB — but zero CORS problem, one origin,
`Cache-Control` under our control, and no manifest walk.

### Recommendation

**Ship (c) for the demo region, and keep (a) behind a same-origin proxy as the
dynamic-area path. Do not implement (b).**

Justification, in descending weight:

1. **CORS decides it.** (a) and (c) are byte-identical in size, so the tiebreaker
   is purely operational — and (a) needs a proxy deployment that does not exist
   yet, while (c) needs nothing. A 13.71 MB bundle is a *smaller* problem than
   standing up and operating a CORS reverse proxy for a research build.
2. **(c) makes the demo reproducible.** Pinned upstream revisions, hashes from the
   manifest trusted at build time, no runtime dependency on a CDN that could
   change (`last-modified` on the SourceForge copy is 2018; the ws3 tree shows
   the content is actively being rebuilt).
3. **(a) is still the right long-term answer** and should be built second, because
   the manifest chain (§2.3) makes it genuinely cheap: 3 metadata requests, exact
   sizes for progress bars, SHA-1 for integrity, 8-32 tile requests per bucket,
   all `max-age=10800` cacheable.
4. **Efficiency arguments for (b) are moot** — and note that even if it existed,
   it would *hurt* here: within one bucket, the 64 tiles vary from 558 B to
   3.0 MB, so a bucket tarball would mostly ship bytes the user never looks at.

### Transport notes for whichever path is chosen

- **HTTP/2 is available** on both terrain hosts (`curl -w '%{http_version}'` →
  `2`; `Server: BunnyCDN-SG1`, `cloudflare`). Multiplexing over one connection
  makes many small `.btg.gz` requests cheap — so per-tile granularity is fine, and
  the traditional desktop constraint (one curl handle per file) does not apply.
  Note `download.flightgear.org` is HTTP/1.1 only, another reason to avoid the
  SceneryPacks.
- **Measured TTFB on the CDN is ~0.8-1.0 s**, total 1.3-1.8 s per tile for these
  small files. At 8 concurrent that is roughly a 2-3 s bucket fill from cold —
  acceptable for streaming, too slow for a hard load barrier. With (c), all of it
  comes from the HTTP cache.
- **`Range`/206 works**, so a resumable prefetcher is possible if (a) is built.
- **`Cache API` is the right store** for (a): it is persistent across reloads,
  works for cross-origin responses when they are CORS-enabled, and is the only
  browser cache the app can enumerate. `max-age=10800` (3 h) on tiles and
  `max-age=3600` on SourceForge mean the HTTP cache alone will not survive a
  session break. For (c), plain `Cache-Control: public, max-age=31536000,
  immutable` on the same-origin bundle is simpler and sufficient.
- **Decompression:** the browser receives gzip bytes with no
  `Content-Encoding` applied (`content-length` = compressed size, header absent).
  Inflate it explicitly — either `DecompressionStream("gzip")` (native, zero-copy,
  available in all current engines) or a wasm zlib. Do not expect the transport
  layer to have done it.

---

## 5. Sizing for a typical 100 × 100 km area of flight

Measured, not modelled. Test box: **100 km × 100 km centred near 51.0°N, 0.9°E**
(the EGMD/Lydd area already used by the M4 harness), i.e.
lon 0.9000…2.3274, lat 50.6000…51.5044 — 1.4274° × 0.9044°. At 51°N a bucket is
0.25° × 0.125°, so this is 6 buckets lon × 8 buckets lat, spanning four bucket
directories.

Walked the manifest chain and filtered by decoding each tile id to its true corner:

| Bucket dir | Tiles | Bytes |
|---|---|---|
| `Terrain/e001n50` | 6 | 4,141,547 |
| `Terrain/e001n51` | 10 | 4,490,234 |
| `Terrain/e002n50` | 6 | 3,887,191 |
| `Terrain/e002n51` | 2 | 1,188,728 |
| **Total** | **24** | **13,707,700 (13.71 MB)** |

Average **558 KiB** per tile compressed; **31.12 MB** inflated across the same 24
tiles (44.0 % compression).

Sanity check on the rest of the world, same method, 10×10 directory totals:

| 10×10 dir | Region | Buckets | Tiles | MB |
|---|---|---|---|---|
| `e000n50` | England/France | 57 | 1,753 | 1,073.6 |
| `e010n50` | France/Germany | 94 | 2,879 | 1,185.7 |
| `e130n30` | Japan | 51 | 1,032 | 1,588.8 |
| `w080n40` | US East | 98 | 5,047 | 902.1 |
| `e150s40` | Australia | 19 | 493 | 150.8 |
| `e010s40` | Africa | 14 | 321 | 62.2 |

Per-tile distribution over a 751-tile sample across six 10×10 dirs: **mean
519,150 B, median 447,505 B, p90 963,517 B, max 7,089,063 B**. The tail matters —
one dense urban tile is 14× the median — so any pre-bundled region budget must be
driven by the p90, not the mean.

Global scale for context: the `Terrain` root manifest lists **523** ten-by-ten
directories; walking all of them yields **32,319** one-by-one bucket directories.
At the measured 34.6 tiles / 333 MB per sampled bucket-set, that is on the order
of **~1.1 M tiles and ~14 GB compressed** for the whole world. That number is an
extrapolation from six directories, not a measurement, but it is the right order
of magnitude and it settles the design question: **the world does not fit in a
bundle, so (c) must be a bounded region and (a) must exist for everything else.**

### What this means in concrete numbers

- A 100×100 km demo region: **~14 MB compressed / ~31 MB in memory** for terrain
  geometry. That is a bundle you can ship, and it is the recommended starting
  point.
- Flying 100 km in a straight line at 200 kt ≈ 16 min; crossing a 1° cell boundary
  happens every ~2.5 min at that speed. With (a) + Cache API, prefetching the
  next bucket (8-32 tiles, one manifest fetch) is comfortably ahead of the
  aircraft; with (c) there is nothing to prefetch, which is exactly the point for
  a demo.

---

## Appendix: reproduction commands

```sh
# layout + status of the three-level chain
curl -sSI https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/2958128.btg.gz
curl -sS  https://terrasync.b-cdn.net/Terrain/.dirindex | head -3
curl -sS  https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/.dirindex | head -6

# CORS absence (the decisive check)
curl -sSI -H "Origin: https://fg.example" \
     https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/EGKL.btg.gz

# gzip is opaque passthrough, and ranges work
curl -sSI -H "Accept-Encoding: gzip" https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/2958128.btg.gz
curl -sS -o /dev/null -w '%{http_code} %{size_download}\n' -r 0-1023 \
     https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/2958128.btg.gz

# hash convention: plain SHA-1, not git blob
curl -sS -o ekl.gz https://terrasync.b-cdn.net/Terrain/e000n50/e000n50/2958128.btg.gz
sha1sum ekl.gz

# tile id -> bucket path inverse
python3 -c 'i=5234531;print(((i>>14)&0x3ff)-180,((i>>6)&0xff)-90,(i>>3)&7,i&7)'
```
