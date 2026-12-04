# M4 — Aircraft catalogue for a browser launcher

**Status**: research note. No repo files touched other than this one.
**Method**: HTTP reads only (`curl -sI` / `curl -s`, GitLab HTTP API) plus local reads of `/root/flightgear`, `/root/simgear`, `/root/fgdata-sparse`. Nothing compiled, nothing built.
**Evidence labels**: **[V]** = verified now by a request/read whose status+bytes are quoted; **[I]** = inference from code or from a partial sample, explicitly marked.

All probes were made on 2026-12-04 (UTC). Byte counts are `content-length` (HEAD) or `size_download` (GET) unless labelled "catalog", which means the value the catalogue *declares*.

---

## 1. Where fgdata exposes an aircraft directory listing — and the TerraSync manifest chain

### 1.1 The manifest grammar (from the code, not guessed) [V]

`/root/simgear/simgear/io/HTTPRepository.cxx`:

* `:55` `DIR_INDEX_FILENAME = "dirindex.txt"`, `:56` `LEGACY_DIR_INDEX_FILENAME = ".dirindex"`. Both names are accepted, and `:484-492` notes both may coexist during migration — the new name wins.
* `:769-845` `parseDirIndex()`: first line `version:1` (checked `:797-811`), then `path:<dir>`, `time:<yyyymmdd-hhmmZ>`, then one line per entry:
  * `d:<name>:<sha1>` — subdirectory
  * `f:<name>:<sha1>:<size>` — file
  * `t:<archive.tgz>:<sha1>:<size>` — archive
* `:831-833`: a filename may not contain `/` or `\` (security check). Comments start with `#`.
* `:240-253` `indexFilePath()`: index lives at `<repo-url>/<path>/dirindex.txt`, legacy fallback `.dirindex`.

So a manifest gives us **names, sha1s and sizes — but only for files that exist under that directory**. It cannot invent aircraft that TerraSync does not carry.

### 1.2 The chain, actually walked on both hosts [V]

| URL | Status | Bytes | Notes |
|---|---|---|---|
| `https://terrasync.b-cdn.net/` | 200 | 958 | HTML listing |
| `https://terrasync.b-cdn.net/dirindex.txt` | 200 | 314 | `version:1` / `path:` / `time:20261203-02:23Z`, then `d:Airports`, `d:Models`, `d:Objects`, `d:Terrain`, `t:Airports_archive.tgz:<sha1>:11289169` |
| `https://terrasync.b-cdn.net/.dirindex` | 200 | 314 | legacy name, byte-identical |
| `https://terrasync.b-cdn.net/Models/.dirindex` | 200 | 966 | contains `d:Aircraft:678837fd…` |
| `https://terrasync.b-cdn.net/Models/Aircraft/dirindex.txt` | 200 | 45930 | `text/plain`, header `version:1` / `path:Models/Aircraft` |
| `https://terrasync.b-cdn.net/Models/Aircraft/.dirindex` | 200 | 45930 | `application/octet-stream`, byte-identical content |
| `https://terrasync.b-cdn.net/Terrain/.dirindex` | 200 | 26696 | |
| `https://terrasync.b-cdn.net/Airports/.dirindex` | 200 | 1704 | |
| `https://flightgear.sourceforge.net/scenery/dirindex.txt` | 200 | 314 | **byte-identical** to b-cdn root (`time:` line included) |
| `https://flightgear.sourceforge.net/scenery/Models/Aircraft/dirindex.txt` | 200 | 45930 | byte-identical to b-cdn (`cmp` SAME) |
| `https://flightgear.sourceforge.net/scenery/` | 200 | 2593 | HTML listing |
| `https://flightgear.sourceforge.net/scenery/Aircraft/dirindex.txt` | **404** | 1710 | |
| `https://flightgear.sourceforge.net/scenery/Aircraft/.dirindex` | **404** | 1707 | |

One anomaly worth recording: the *first* GET of `Models/Aircraft/.dirindex` returned `000 0` (connection failed); an immediate retry returned `200 45930`. Treat transient `000`s on b-cdn as retryable, not as absence.

### 1.3 `Models/Aircraft` is flat and is **not** a player-aircraft catalogue [V]

The 45,930-byte manifest contains **677 `f:` lines and zero `d:` lines**. There is no per-aircraft subdirectory anywhere in it. Example rows:

```
f:737-01.png:767d127a297eeb09e7699c2f3b1c9df629a145db:13321
f:737-800-ARG.ac:6ceee67b7e7676461a2c7381096c367d6be6a621:354413
```

These are shared **static/AI models** (one `.ac`/`.png`/`.xml` per aircraft *type*, sharing a flat namespace). Asset fetch proof: `https://terrasync.b-cdn.net/Models/Aircraft/737-01.png` → 200, 13,321 B, `image/png`; the SourceForge copy returns the same 13,321 B.

### 1.4 The answer to Q1 is negative [V]

Every aircraft-class path under TerraSync 404s on **both** hosts (b-cdn errors are a 162-byte nginx body; SourceForge errors are 1690–1713-byte HTML):

`Aircraft`, `Aircraft/.dirindex`, `Aircraft/dirindex.txt`, `ws2/Aircraft/.dirindex`,
`Models/Aircraft/ufo/.dirindex`, `Models/Aircraft/ufo/dirindex.txt`,
`Models/Aircraft/ASK13/.dirindex`, `Models/Aircraft/ASK13/dirindex.txt`,
`Models/Aircraft/c172p/.dirindex`, `Aircraft/c172p/c172p-set.xml`.

**Conclusion [V]: TerraSync does not carry player aircraft at all.** It carries terrain, airports, objects, and the flat static-model set. A launcher that wants flyable aircraft cannot build its catalogue from the manifest chain — no amount of manifest walking will surface `c172p`, `ufo`, etc.

### 1.5 What *does* serve aircraft: FGAddon

FGAddon is SourceForge-only. `https://gitlab.com/flightgear/fgaddon` → 403 `sign_in`; the GitLab API for that project → 404 `{"message":"404 Project Not Found"}`. `https://sourceforge.net/p/flightgear/fgaddon/` → 200. [V]

Two hosts carry the per-aircraft zips:

| Host | Base URL | Root dir autoindex |
|---|---|---|
| BunnyCDN (canonical, matches catalogue `<base-url>`) | `https://fgaddon.b-cdn.net/Aircraft-trunk/` | **404** (678 B HTML) |
| ibiblio mirror | `https://mirrors.ibiblio.org/flightgear/ftp/Aircraft-trunk/` | **200**, 122,681 B `text/html`, 697 links / 692 `.zip`, plus `previews/`, `thumbnails/`, `catalog.xml`, `old_catalog.xml` |

The b-cdn CDN has **no directory listing for aircraft** — only the flat-object-root autoindex trick works there (`https://fgaddon.b-cdn.net/Aircraft-trunk/` 404s). So "where is the aircraft directory listing" has exactly one honest answer: **ibiblio's Apache autoindex**, and it is a mirror, not the canonical source.

Mirror drift is real: 23 zips appear in ibiblio's listing but not in `catalog.xml`, and 5 catalogued names are absent from ibiblio's listing — yet 4 of those 5 are reachable directly on b-cdn. Details in §1.6.

### 1.6 ibiblio listing vs catalogue: the 23/5 divergence [V]

Parsed from the 122,681 B autoindex: 692 `.zip` links, 692 unique. Against the 674 catalogue dirs:

**On ibiblio but not in `catalog.xml`** (23): `787-8, A300, ATC, AirCrane, Albatross, Antares23E, C4, DA62, DC-10-30, EV55, Ka8B, L13, MD11, PC-12, Q400, QSeries, SZD55, c182, dhc8, e-flash, marchetti, ornithopter, tu154`.
**In `catalog.xml` but absent from ibiblio's listing** (5): `787` (url `787.zip`), `BAC-167-Strikemaster`, `EADS-HC-144`, `Mooney-M20M`, `Nikitin-Shevchenko-IS1`.

Spot-checked on both hosts:

```
c182:                  ibi=200/265541      bcdn=404/678
tu154:                 ibi=200/1381959     bcdn=404/678
ornithopter:           ibi=200/3432117     bcdn=404/678
AirCrane:              ibi=200/22626304    bcdn=404/678
BAC-167-Strikemaster:  ibi=404/341         bcdn=200/28662769
Mooney-M20M:           ibi=404/341         bcdn=200/7232493
EADS-HC-144:           ibi=404/341         bcdn=200/42865413
Nikitin-Shevchenko-IS1:ibi=404/341         bcdn=200/23728937
787.zip:               ibi=404/341         bcdn=200/221833419
```

Two conclusions: (a) **the autoindex is not authoritative** — the ibiblio mirror is partial/stale in both directions; (b) the b-cdn set is the superset for the *catalogued* aircraft. Since 4/5 catalogued-but-unlisted names are live on b-cdn, the `catalog.xml` list is the better inventory of "installable aircraft".

**Do not derive the aircraft list from the autoindex** — it contains 23 entries with no catalogue metadata (no thumbnail, no name, no md5, no revision) and is missing 5 catalogued aircraft.

---

## 2. Layout of `Aircraft/<name>` — set-file convention and real byte sizes

### 2.1 The convention is `<dir>/<something>-set.xml`, and the stem is *not* reliably the id or the dir [V]

Read from `/root/flightgear/src/GUI/LocalAircraftCache.cxx`:

* `:479-491`, `:483-484`: scan `globals->get_aircraft_paths()`, `QStringList filters; filters << "*-set.xml";`
* `:486`: `entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)` — one level of directories
* `:500-512`: inside each directory, every file matching `*-set.xml` becomes an `AircraftItem` via `initFromFile(childDir, absolutePath)`
* `:48` `AircraftItem::initFromFile(QDir dir, QString filePath)`

So *any* `*-set.xml` in an aircraft directory is a first-class aircraft as far as FG is concerned. The id/dir/set-file names only happen to coincide often; they are three different strings. Verified traps:

| Catalogue id | `<dir>` | `<url>` | set file inside the zip | thumbnail file |
|---|---|---|---|---|
| `c172r` | `c172r` | `c172r.zip` | `c172r/c172r-set.xml` | `c172r/thumbnail.jpg` |
| `ask13` | `ASK13` | `ASK13.zip` | `ASK13/ask13-set.xml` **and** `ASK13/ask13-passenger-set.xml` | `ASK13/thumbnail.jpg` |
| `717-200` | `717` | `717.zip` | — | `thumbnails/717_thumbnail.jpg` |
| `737-800` | `737NG` | — | — | — |
| `738` | `737-800` | — | — | — |
| `strikemaster` | `BAC-167-Strikemaster` | `BAC-167-Strikemaster.zip` | — | `thumbnails/BAC-167-Strikemaster_thumbnail.jpg` |
| `787-9-GEnx` | `787` | `787.zip` | — | `thumbnails/787_thumbnail.jpg` (1,443,545 B!) |

Across all 674 packages, **`dir != id` for 499 of them** [V]. And 3 packages declare no `<thumbnail>`/`<thumbnail-path>` at all: `KC-10A` (name "KC-10A McDonnell Douglas KC-10A Extender (CF6-50C)", dir `DC-10`, 95,834,261 B), `MD-12` (41,421,645 B), `MFI-9B` (dir `MFI-9`, 831,090 B).

**Consequence for the catalogue generator**: the model file must come from the zip's own internal layout (`<dir>/…-set.xml`), not from string concatenation of id/dir. Note `ASK13.zip` contains two set files — a naive "one dir = one aircraft" assumption already breaks on a glider.

### 2.2 Minimal aircraft, measured end to end — `ufo` [V]

`ufo` is fgdata-only (not in FGAddon; `https://fgaddon.b-cdn.net/Aircraft-trunk/ufo.zip` → **404**, and ibiblio also 404). Local sparse clone `/root/fgdata-sparse/Aircraft/ufo`:

```
TOTAL 1,074,576 B / 29 files
  Models/      916,390   (ufo.ac 861,109; cursor.ac 31,620; sign.rgb 8,637)
  Nasal/        45,175   (ufo.nas 26,264)
  Dialogs/      28,364
  gui/          24,941
  Instruments/  12,623
  ufo-set.xml   22,394
  thumbnail.jpg  3,667
```

`ufo-set.xml` supplies `<model><path>Aircraft/ufo/Models/ufo.xml</path>`, `<description>UFO</description>`, and **no `<thumbnail>` element** (0 matches for `<thumbnail>`). `mibs-set.xml` (second set file in the same dir) points at `Aircraft/ufo/Models/mibs.ac`.

Online raw reads confirm the clone is served identically: `https://gitlab.com/flightgear/fgdata/-/raw/next/Aircraft/ufo/thumbnail.jpg` → 200, 3,667 B `image/jpeg`; `…/ufo/ufo-set.xml` → 200, 22,394 B. [V]

### 2.3 The smallest FGAddon aircraft — `c172r` [V]

`c172r.zip` = **102,498 B** compressed (catalog claims 102,498 — this one matches), 17 files, 376,350 B uncompressed:

```
c172r/Models/c172-dpm.ac          106,984
c172r/Models/c172-02.rgb           68,623
c172r/Models/c172-01.rgb           63,595
c172r/c172r.xml                    35,088
c172r/Panels/Textures/panel-bg.rgb 26,832
c172r/c172-sound.xml                5,332
c172r/c172r-set.xml                 3,009
c172r/thumbnail.jpg                 6,878   (compressed 6,844 — a JPEG, doesn't deflate)
```

Its `c172r-set.xml` has `<sim><description>Cessna 172R</description></sim>` and **no `<thumbnail>`, no `<previews>`**. Model: `<model><path>Aircraft/c172r/Models/c172-dpm.xml</path></model>`.

### 2.4 A bigger one — `dhc6` and `ASK13` [V]

`dhc6.zip` = **159,636,648 B**, 618 files, 177,010,232 B uncompressed. Extension histogram `xml 242, png 205, ac 74, nas 35, wav 20, eff 19, jpg 17, txt 4`. Largest members:

```
13,043,478  dhc6/Sounds/dhc6-engine-starter.wav
 5,270,648  dhc6/Models/Effects/interior/lightmap1.png
 4,679,862  dhc6/Models/Flightdeck/panel.png
 3,952,609  dhc6/Models/Flightdeck/trim-console-cover.png
 3,942,941  dhc6/Models/Liveries/C-FDHT-R.png
 3,001,878  dhc6/Paintkit/dhc6_paintkit.svg
```

`ASK13.zip` = **7,503,628 B** by HEAD (catalog claims 8,593,101 — **stale by +14.5%**), 131 files, 10,936,949 B uncompressed. Largest: `Models/cockpit.ac` 1,877,793; `Models/ask13.ac` 692,251; `Models/Effects/normals.png` 545,821; `Models/Pilots/pilots.ac` 532,295; `Sounds/wind-ask13.wav` 488,572.

The shape of a typical aircraft directory is therefore: `Models/*.ac|x |.xml|.png|.rgb`, `<name>-set.xml`, `<name>-sound.xml`, `<name>.xml`, `Nasal/*.nas`, `Dialogs/*.xml`, `gui/*.xml`, `Instruments/`, `Sounds/*.wav`, and (FGAddon only) `thumbnail.jpg`.

---

## 3. Is there an existing machine-readable catalogue? Yes — FGAddon `catalog.xml`

### 3.1 It exists and one request gets everything [V]

| URL | Status | Bytes | Type / headers |
|---|---|---|---|
| `https://fgaddon.b-cdn.net/Aircraft-trunk/catalog.xml` | 200 | **1,614,899** | `application/xml`, `cache-control: public, max-age=2592000`, `etag: W/"6b1207a7-191283"`, **no** `access-control-allow-origin` |
| same, `Accept-Encoding: gzip` | 200 | **184,081** | `content-encoding: gzip` (curl's `--compressed` got 174,481 locally with gzip -9) |
| same, `Accept-Encoding: br` | 200 | **168,388** | `content-encoding: br` |
| same, `Accept-Encoding: zstd` | 200 | — | `content-encoding: zstd` (b-cdn honours all three — use `br`) |
| `https://mirrors.ibiblio.org/flightgear/ftp/Aircraft-trunk/catalog.xml` | 200 | 1,611,246 | **sha1 differs** from b-cdn → mirror drift |
| `https://mirrors.ibiblio.org/flightgear/ftp/Aircraft-trunk/old_catalog.xml` | 200 | 2,002,981 | last-modified 2026-09-15 |

b-cdn sha1 of `catalog.xml` = `2690db59e089ffa353ccfb0ed059de4ad7322fef`; ibiblio = `cde040a9bca645659e8802a158a231f0166e82c6`.

It is *not* served from fgdata: `https://gitlab.com/flightgear/fgdata/-/raw/next/catalog.xml` → 404 (2,535 B) and `…/next/Aircraft/catalog.xml` → 404 (2,535 B). [V]

### 3.2 What is in it — 674 packages, 298 variants [V]

Header: `<id>org.flightgear.fgaddon.trunk</id>`, `<base-url>https://fgaddon.b-cdn.net/Aircraft-trunk/</base-url>`, one `<url>` pointing at itself, `<version n="2">2024.2.*</version>`, `<version n="3">2025.*</version>`. Three `<git-head>` entries carry `<path>`/`<hash>` but no `<id>` (a320-git, 787-family, mooney-m20m-git) — these are *not* aircraft entries and must be filtered.

Element counts across the document:

```
name 674  status 674  id 674  dir 674  url 674  revision 674  md5 674  file-size-bytes 674
thumbnail 671   thumbnail-path 671   (all literally "thumbnail.jpg")
preview 2989    tag 5464    rating 561 (all whitespace-only; 113 packages have none)
author 530      minimum-fg-version 403 (357 of them "2018.2.0")
authors 149     description 96     urls 13   maintainers 7   localized 4   user-rating 3   pbr-model 2
```

168 packages have `<variant>` children. Status distribution is messy free text: `Alpha 261, alpha 87, beta 62, early production 48, "" 42, production 36, development 25, early-production 18, …` — case and hyphenation are inconsistent, so any UI badge must normalise it.

`<variant>` sample (`4cv`): `<id>4cvPolice</id>`, `<name>4 CV Renault Police (YASim)</name>`, `<variant-of>4cv</variant-of>`, `<preview>` with `<type>interior</type>`, `<url>previews/4cv_Previews/4cv-0.png</url>`, `<path>Previews/4cv-0.png</path>`.

Preview counts per package: `[(0,201), (7,157), (6,150), (8,45), (5,25), (3,23), …]`; 473 packages have at least one `<preview>`.

All zip URLs in `<url>` are **relative** (`14bis.zip`, `c172r.zip`) and must be resolved against `<base-url>`. Verified: 20 random resolved URLs all → 200.

### 3.3 Catalogue sizes are upper bounds, not truth [V]

HEAD-swept all 674 zips on b-cdn: **674/674 returned 200**, total **16,683,919,229 B (16.68 GB)**, min 7,915 B, median 19,092,895 B, max 450,399,371 B.

Against the catalogue's own `file-size-bytes`:

* identical for **226 / 674**
* drift range **−40.37% … +0.94%**, median **−7.46%**
* **443 packages are smaller** than declared, only **1** is larger

So the catalogue is systematically over-declaring (it records the uncompressed-ish or pre-revision size). Named examples: `ASK13` catalog 8,593,101 → actual 7,503,628 (−12.7%); `SF25C` 14,358,370 → 10,768,873 (−25.00%); `SaabJ35F` −12.43%; `hv220` −12.57%; `da40` −10.07%.

**Rule for CI/launcher: HEAD each zip (or pin revision+md5 and record the measured size); use `file-size-bytes` only as an upper bound for a progress bar.**

### 3.4 Cost to get the full list: one request

`catalog.xml` is the whole catalogue in one GET: 1.61 MB raw, **168 KB with `Accept-Encoding: br`**. That is the entire answer to "how many aircraft exist and what are they called" for ~0.17 MB.

---

## 4. Thumbnails — conventions and what the launcher actually does

### 4.1 Two different thumbnail conventions coexist [V]

**(a) FGAddon shared directory**: `https://fgaddon.b-cdn.net/Aircraft-trunk/thumbnails/<Dir>_thumbnail.jpg`. Keyed by **`<dir>`, not `<id>`** — verified by the catalogue itself: 497 packages have a thumbnail whose basename equals `dir` while differing from `id`. Also verified live:

```
thumbnails/c172r_thumbnail.jpg        200   6,878 B  image/jpeg
thumbnails/ASK13_thumbnail.jpg        200   7,740 B  image/jpeg
thumbnails/c172p_thumbnail.jpg        200   7,208 B  image/jpeg
thumbnails/dhc6_thumbnail.jpg         200   9,960 B  image/jpeg
thumbnails/Citation_thumbnail.jpg     200   6,932 B  image/jpeg
thumbnails/14bis_thumbnail.jpg        200  14,828 B  image/jpeg
thumbnails/717_thumbnail.jpg          200   9,042 B  image/jpeg
thumbnails/737-800_thumbnail.jpg      200   9,854 B  image/jpeg
thumbnails/A320-family_thumbnail.jpg  200  45,867 B  image/jpeg
thumbnails/787_thumbnail.jpg          200 1,443,545 B image/jpeg   <-- outlier
thumbnails/BAC-167-Strikemaster_thumbnail.jpg 200 16,151 B
```

404s (678 B BunnyCDN HTML): `thumbnails/ufo_thumbnail.jpg` (ufo is fgdata-only), `thumbnails/C172P_thumbnail.jpg` (**case matters** — the catalogue spells it `c172p`), `thumbnails/DC-10_thumbnail.jpg`, `thumbnails/MFI-9_thumbnail.jpg`, `thumbnails/MD-12_thumbnail.jpg`.

Sizes are identical on b-cdn and ibiblio for the files checked.

**Pixel dimensions**: 171×128 for `c172r`, `ASK13`, `dhc6`; `A320-family` is 686×523. So most thumbnails are already the launcher's grid size (see §4.2), but not all — a catalogue must not assume 171×128.

**(b) In-repo per-aircraft file**: `Aircraft/<dir>/thumbnail.jpg`, referenced as `thumbnail-path` = `thumbnail.jpg` in every catalogued package. Verified: `Aircraft/ufo/thumbnail.jpg` 200/3,667 B; `c172r.zip → c172r/thumbnail.jpg` sha1 `1ead0bde…` is **byte-identical** to the CDN `thumbnails/c172r_thumbnail.jpg`; `ASK13.zip → ASK13/thumbnail.jpg` sha1 `62b18303…` matches `thumbnails/ASK13_thumbnail.jpg`. So convention (a) is a *copy* of (b) for the 671 packages that have one.

### 4.2 The launcher's preview mechanism, with citations [V]

`/root/flightgear/src/GUI/LocalAircraftCache.cxx`:

* `:69` `ls.strings["name"] = …sim->getStringValue("description").trimmed()` — display name comes from `<sim><description>`.
* `:58-68` `<sim>` missing → reject; `exclude-from-gui` → skip.
* `:72-81` `<sim><rating>` → 4 ratings via `ratingFromProperties(ratingsNode, i)`; `desc` from `long-description`; `:85` `variant-of`.
* `:113-138` `<sim><previews><preview><path>`; the code strips the `"Aircraft/" + dir.dirName() + "/"` prefix (ticket 2644 workaround); `:131` `qWarning() << "Missing local preview file"` then `continue`.
* `:140-143` — **the fallback that matters**:
  ```cpp
  if (sim->hasChild("thumbnail")) {
      thumbnailPath = QString::fromStdString(sim->getStringValue("thumbnail"));
  } else {
      thumbnailPath = "thumbnail.jpg";
  }
  ```
* `:147-150` `urls/home-page`, `urls/support`, `urls/wikipedia`, `urls/community`.
* `:483-486` scan filter `"*-set.xml"` over subdirectories; `:512` `initFromFile`.

`/root/flightgear/src/GUI/QmlAircraftInfo.cxx`:

* `:328` `uri()`, `:352` `name()`, `:488` `previews()`, `:983-996` `tags()`.
* `:531-540` `thumbnail()`: installed → `QUrl::fromLocalFile(resolveItem()->thumbnailPath)`; otherwise `_package->thumbnailForVariant(_variant)`, and if that local path exists use it, else return `QUrl(t.url)` (the remote URL). This is exactly the "works offline, falls back to CDN" split a browser build needs to replicate.
* `:500` `previewsForVariant(_variant)`.

`/root/flightgear/src/GUI/ThumbnailImageItem.cxx`:

* `:120-145` `setAircraftUri()`; `:129` `package:` prefix → `globals->packageRoot()->requestThumbnailData(packageId())`.
* `:135` local branch → `aircraftSetPath.dir().filePath("thumbnail.jpg")`.
* then `QImage::load` → `setImage`, else `qWarning() << "failed to load thumbnail from:"` + `clearImage()`.

`/root/flightgear/src/GUI/qml/AircraftGridDelegate.qml`:

* `:41` `id: thumbnailBox`, `:42-44` `width: 172`, `height: 128`
* `:50-51` sized from `thumbnail.width/height`; `:54` `id: thumbnail` (`ThumbnailImage`, `aircraftUri: model.uri`, `maximumSize 172×128`)
* `:59+` Install button bound to `LocalAircraftCache.PackageNotInstalled` → `_launcher.requestInstallUpdate(model.uri)` (`LauncherController.cxx:785`).

Same 172×128 pattern in `AircraftCompactDelegate.qml` (:50, :53), `AircraftDetailsView.qml` (:88-106), `Summary.qml` (:197-210); `AircraftPreviewPanel.qml` (:10, :38-39) uses `previews`.

Server side (`/root/simgear/simgear/package/`):

* `Package.cxx:630-640` `thumbnailForVariant(vIndex)` — if the variant lacks `thumbnail`/`thumbnail-path`, fall back to package props; returns `{thumbnail, thumbnail-path}`.
* `Package.cxx:434` `thumbnailUrls()` resolves relative URLs against the catalogue base URL.
* `Root.cxx:256-263` `thumbnailUrls()`; `:291-301` persistent thumbnail cache under `ThumbnailCache/<hash>…` with 14-day max age (`~:206-217`); `:432` in-memory `thumbnailCache` map.
* `Catalog.cxx:158` the downloader GETs `catalog.xml`, requires HTTP 200, `readProperties()`, caches to `installRoot/catalog.xml`.

**Two consequences**: (1) the launcher's grid cell is 172×128 and the FGAddon thumbnails are 171×128 — they are already the right size, no resizing needed; (2) many set files (`c172r`, `ufo`) declare **no** `<thumbnail>` at all, so a catalogue generator must supply the thumbnail from the `thumbnails/<dir>_thumbnail.jpg` convention rather than by parsing set files.

### 4.3 Total thumbnail cost [V]

ibiblio's `thumbnails/` autoindex (`https://mirrors.ibiblio.org/flightgear/ftp/Aircraft-trunk/thumbnails/`, 200, 131,305 B) lists **687 files / 687 parsable rows**, summing to **8,448,307 B ≈ 8.45 MB**, mean 12,297 B, median 9,011 B.

Restricted to exactly the 671 thumbnails the catalogue refers to and that exist: **666 matched, 8,178,380 B ≈ 8.18 MB** (mean 12,279 B). The 5 unmatched are the known drift cases (`BAC-167-Strikemaster`, `EADS-HC-144`, `Nikitin-Shevchenko-IS1`, `787`, `Mooney-M20M`) — but 3 of those 5 *do* exist when fetched directly by name (`787` 1,443,545, `BAC-167-Strikemaster` 16,151, `EADS-HC-144` 18,615, `Nikitin-Shevchenko-IS1` 17,727, `Mooney-M20M` 40,311), so the autoindex is incomplete rather than the files being absent.

Practical figure for staging all thumbnails: **≈8.5–11 MB** depending on how the outliers (`787` at 1.4 MB, `Millesime` at 195,788 B, `f16` at 119,705 B) are handled.

### 4.4 The `<preview>` PNGs are unusable for a grid [V]

`previews/` autoindex is 200 / 104,020 B with 484 subdirectories. Sample: `https://mirrors.ibiblio.org/flightgear/ftp/Aircraft-trunk/previews/14bis_Previews/14bis-0.png` → 200, **321,676 B**, 1612×1022. `dhc6_Pics/` = 15 files totalling **6,850,867 B**. Use thumbnails in the grid; keep previews behind a click.

---

## 5. Proposed minimal JSON schema + exact CI steps

### 5.1 Schema (one request for the grid)

```json
{
  "schema": 1,
  "generated": "2026-12-04T01:20:00Z",
  "base": "https://fgaddon.b-cdn.net/Aircraft-trunk/",
  "catalogSha1": "2690db59e089ffa353ccfb0ed059de4ad7322fef",
  "count": 674,
  "aircraft": [
    {
      "id": "c172r",
      "name": "Cessna 172R",
      "dir": "c172r",
      "model": "c172r/c172r-set.xml",
      "thumb": "thumbnails/c172r_thumbnail.jpg",
      "thumbW": 171,
      "thumbH": 128,
      "zip": "c172r.zip",
      "bytes": 102498,
      "md5": "…",
      "rev": "…",
      "status": "production",
      "minFg": "2018.2.0",
      "tags": ["…"],
      "variants": [
        { "id": "4cvPolice", "name": "4 CV Renault Police (YASim)", "variantOf": "4cv" }
      ]
    }
  ]
}
```

Notes that are *requirements*, not preferences:

* `model` must be the path **inside the zip** (`<dir>/<…>-set.xml`), discovered by listing the zip — not `dir + "/" + id + "-set.xml"`. `ASK13` contains two set files.
* `thumb` is a path relative to `base`/staging root; it is **not** derivable from `id` (497 cases where `dir ≠ id`).
* `variants` inline (298 total) or omitted with a second request for the detail page.
* `status` normalised to a small enum (`alpha|beta|production|development|unknown`) — the raw values are free text.

### 5.2 Measured payload sizes [V]

Computed over all 674 entries, `json.dumps(separators=(',',':'))`:

| Variant | plain bytes | gzip -9 | per aircraft |
|---|---|---|---|
| minimal `{id,name,thumb}` | **64,593** | **14,163** | ~96 B |
| mid `{id,dir,name,model,thumb,zip,bytes,md5,status,rev,minFg,tags}` | **127,508** | **28,069** | ~190 B |
| full (all metadata incl. variants refs) | 254,167 | 58,197 | ~377 B |
| variants array alone (298) | 24,237 | 5,967 | — |

Per-entry spot checks: `c172r` 120 B, `ASK13` 134 B, `dhc6` 162 B, `A320-family` 163 B.

**A single ~64 KB JSON (14 KB gzipped) plus staged thumbnails is the whole launcher grid.** That is the deliverable.

### 5.3 Exact CI steps

Constraints this satisfies: no CORS on catalog/zips (see §6.3), nothing compiles, CI only reads and stages into the served directory.

1. **Fetch the catalogue once, brotli-preferred.**
   `curl -sS --compressed -o catalog.xml https://fgaddon.b-cdn.net/Aircraft-trunk/catalog.xml`
   (b-cdn returns `br` at 168,388 B; `gzip` at 184,081 B.) Verify `etag`/`sha1` against the pinned value and fail closed on drift.
2. **Parse** with `xml.etree`/`readProperties`-equivalent. Skip `<git-head>` entries (no `<id>`). For each `<package>` take `id, name, dir, url, revision, md5, file-size-bytes, thumbnail, thumbnail-path, minimum-fg-version, status`, all `<tag>`, all `<variant>`.
3. **Resolve URLs** against `<base-url>` (they are relative). Pin `https://fgaddon.b-cdn.net/Aircraft-trunk/` — the ibiblio copy is a drifted mirror.
4. **Re-derive sizes with HEAD, never trust `file-size-bytes`.** 443/674 over-declare, up to −40%. For each zip: `curl -sI` → `content-length`; record as `bytes`. Optionally sleep/limit concurrency (674 HEADs at `-P 24` completed in a few minutes here).
5. **Get the set-file name per aircraft.** Two options:
   * cheap: stream the zip's central directory (`curl -r` of the last ~64 KB, or `Accept-Ranges` probe) and read the `*-set.xml` names — avoids downloading 16.68 GB;
   * or sparse-clone fgdata for `ufo`-class aircraft that FGAddon doesn't carry, and read the zip listing for the rest.
   Store `model = "<dir>/<found-set>.xml"`.
6. **Download thumbnails**, one per aircraft, into the served dir: `thumbnails/<dir>_thumbnail.jpg` (≈8.5 MB total). Skip the 3 packages with no `<thumbnail>` and give them a placeholder. Record actual pixel dimensions while writing (171×128 dominates, but `A320-family` is 686×523 and `787` is 1,443,545 B — consider re-encoding the outliers to ≤ 60 KB).
7. **Per-aircraft sparse checkout of fgdata is only needed for non-FGAddon aircraft** (`ufo`, `mibs`, and the base `AI`/`Models` shared trees). The fgdata `Aircraft/` directory is tiny online: `https://gitlab.com/flightgear/fgdata/-/api/v4/projects/flightgear%2Ffgdata/repository/tree?path=Aircraft&ref=next` → 200, 5,267 B at root/45 entries; `Aircraft/` → 200 with exactly 5 entries `Generic, Instruments, Instruments-3d, aisim, ufo` (`page=2` → `[]`). Aircraft content ships per-aircraft zips from FGAddon, not from fgdata.
8. **Emit** `catalogue.json` (schema above) + `thumbnails/` into the same served directory as the WASM build. Brotli/gzip the JSON at build time; serve `catalogue.json` with `Cache-Control: max-age=86400` and content-hash the URL.
9. **Verify before publish**: statuses 200, JSON parses, thumbnail count == aircraft count minus known-missing, every `model` string appears in a real zip listing, `bytes` within ±0 of the HEAD result.

Do **not** try to stage the zips themselves (16.68 GB) — the launcher should fetch one zip on demand.

### 5.4 What each aircraft would need if it *were* bundled (not recommended)

Per aircraft, the minimum for it to be flyable is the whole zip: `*‑set.xml`, `Models/` (`.ac` + textures), `Nasal/`, `Dialogs/`, `gui/`, `Sounds/`, `Instruments/`. For `ufo` that is 1,074,576 B across 29 files (Models 916,390 — dominated by `ufo.ac` at 861,109). There is no smaller "catalogue-only" subset: even the metadata set file alone (`ufo-set.xml`, 22,394 B) is larger than the 96-B catalogue entry it would boil down to.

---

## 6. Three representative aircraft: catalogue-entry cost vs full-aircraft cost

Entry cost = JSON bytes for that aircraft (measured) + its thumbnail (measured). Full cost = HEAD `content-length` of the zip (measured), or tree size for `ufo`.

| Aircraft | Entry (JSON) | Thumbnail | **Catalogue total** | **Full aircraft** | Ratio |
|---|---|---|---|---|---|
| `c172r` (small, 1 set file) | 120 B | 6,878 B | **6,998 B** | 102,498 B | **~15×** |
| `ASK13` (glider, 2 set files, `dir≠id`) | 134 B | 7,740 B | **7,874 B** | 7,503,628 B | **~953×** |
| `dhc6` (big, 618 files) | 162 B | 9,960 B | **10,122 B** | 159,636,648 B | **~15,770×** |
| `ufo` (fgdata-only) | 96 B | 3,667 B | **3,763 B** | 1,074,576 B (29 files) | ~285× |
| `A320-family` (id≠dir, 4 variants) | 163 B | 45,867 B | **46,030 B** | 203,849,581 B | ~4,428× |

**Whole-catalogue bound**: 674 entries + 671 thumbnails ≈ **64 KB JSON + ~8.5–11 MB thumbnails ≈ under 12 MB**, versus **16.68 GB** of zips (1,400× smaller). Even the "mid" schema (127,508 B plain / 28,069 B gzip) plus thumbnails stays ≈ 8.3 MB.

That three-to-four order-of-magnitude gap is the entire argument for a two-phase launcher: **grid instantly from ~64 KB + thumbnails; fetch one zip lazily on Install.**

### 6.1 CORS reality check [V]

Probed with `Origin: https://example.org`:

| Resource | `access-control-allow-origin` |
|---|---|
| `catalog.xml` | **absent** |
| `c172r.zip` | **absent** |
| `Models/Aircraft/dirindex.txt` (TerraSync) | **absent** |
| `thumbnails/c172r_thumbnail.jpg` | **`*`** (+ `access-control-allow-headers`, `access-control-expose-headers`) |

So only the thumbnails are browser-fetchable cross-origin; the catalogue itself and the zips are not. This confirms and extends the earlier established finding: **everything the browser needs must be staged same-origin by CI.** Do not rely on CDN CORS for `catalog.xml`, and never for the zips.

Conditional GET with `If-None-Match` on `catalog.xml` returned `200 1,614,899` (no `304` observed) — don't count on conditional revalidation for the catalogue.

### 6.2 Inferred / not verified

* **[I]** Zip central-directory probing (step 5, option "cheap") was *not* executed. Partial-range zip reads are not openable — a 6 MB range of `737-800.zip` failed `zipfile` with "File is not a zip file", so per-file reads require the full file or a proper EOCD-tail parse. The EOCD-tail approach is plausible but **not verified here**.
* **[I]** `catalog.xml` `<preview>` PNGs are, by convention, screenshots; only `14bis-0.png` and the `dhc6_Pics/` directory were measured.
* **[I]** The exact mapping `id → set-file` for all 674 aircraft is not enumerated; the 5 rows in §2.1 and the `ufo`/`mibs` pair are verified, `dir ≠ id` for 499 is verified, but the full table was not built.
* **Not verified**: whether b-cdn serves an `Aircraft-trunk/.dirindex`, `Aircraft-2020.4/`, `Aircraft-2024.1/`, or a `thumbnails/` index — all probed and **404** (678 B HTML); recorded as absent, not as uninvestigated.
* **Not verified**: `https://sgxp01.sourceforge.net/fgdata/catalog.xml` → redirects to `.io` → 404 (146 B); `…/fgdata/Aircraft-trunk/catalog.xml` 404 (146 B). Dead ends, documented so nobody retries them.

---

## Recommendation

**Build the catalogue from FGAddon `catalog.xml`, stage it + thumbnails same-origin, and fetch aircraft zips lazily.**

1. **Source of truth**: `https://fgaddon.b-cdn.net/Aircraft-trunk/catalog.xml` — one GET, 168 KB brotli / 1.61 MB raw, 674 aircraft / 298 variants, with names, dirs, zips, revisions, md5s and thumbnail paths already present. It is the only machine-readable aircraft catalogue that exists. TerraSync has **no** player aircraft at all (every `Aircraft/...` path 404s on both hosts), and no FGAddon directory autoindex exists on b-cdn.
2. **Pin the b-cdn base URL**, not ibiblio: the mirror's `catalog.xml` sha1 differs from the canonical one and its autoindex is wrong in both directions (23 phantom zips, 5 missing catalogued aircraft).
3. **Never trust `file-size-bytes` or the autoindex**: 443/674 zips are smaller than declared (to −40%, median −7.5%). HEAD each zip and store the measured size; treat the catalogue value as an upper bound for progress bars only.
4. **Derive paths from the archive, not from names**: `dir ≠ id` for 499 of 674; `ASK13.zip` holds two set files; 3 packages have no thumbnail. Read the zip listing for the set-file name and use the `thumbnails/<dir>_thumbnail.jpg` convention for images (many `*-set.xml` declare no `<thumbnail>`, so parsing them is not an option).
5. **Ship two files**: `catalogue.json` (~64 KB, 14 KB gzipped, 96 B/aircraft) and `thumbnails/` (~8.5 MB, already 171×128 matching the launcher's 172×128 grid cell). Total under 12 MB versus 16.68 GB of aircraft zips — a ~1,400× reduction, and the reason a browser launcher can show the whole fleet instantly.
6. **Do not count on CDN CORS**: only thumbnails carry `access-control-allow-origin: *`; `catalog.xml` and every `.zip` have none. CI must copy both into the served directory, which is consistent with the project's existing rule that anything the browser needs is staged by CI.
7. **Exclude `<git-head>` entries** (they have no `<id>`) and normalise the free-text `<status>` field before it reaches a UI badge.
