# M4 — HTML launcher UI (replacing `fglauncher` / `fgqmlui`)

Scope: what the Qt launcher exposes for a first flight, how those choices reach the
simulation, the aircraft set-file contract, the airport/runway metadata a start needs,
a concrete HTML/JS launcher design built on `wasm/m3/index.html`, and what breaks.

All `file:line` citations are from `/root/flightgear` (upstream `next`) and
`/root/fg-fork` (working fork) as read during this investigation. Each section
separates **Verified** (read in the source) from **Inferred** (design reasoning).

Status of this document: **partial**. Items marked *not verified* were not
confirmed by reading source before the write-up cutoff.

---

## 1. User-visible Qt launcher options, and the minimal first-flight set

### 1.1 Page structure (Verified)

`src/GUI/qml/Launcher.qml` is the sidebar shell:

- `:9` `id: root`; `:12` `startupPagesModel`; `:36` `inAppPagesModel`
- `:57` `firstRun` item; `:119` sidebar; `:144` `settings`; `:154` `environment`;
  `:164` `pageLoader`; `:175` `notifications`; `:203` `menu`; `:230` `popupOverlay`

So the sidebar exposes five content pages: **Summary, Aircraft, Location,
Environment, Settings**, plus **Add-ons** and **Help**.

`src/GUI/qml/Summary.qml` is the read-back summary that ultimately drives "Fly":
`:150` "Aircraft:", `:282` "Choose the starting condition of the aircraft",
`:314` "Location:", `:335` "Click to view and change the current location.",
`:361` "Flight Plan:", `:382` "Settings:".

### 1.2 Aircraft page (Verified)

`src/GUI/qml/AircraftList.qml`:

- `:77` "Installed Aircraft", `:94` installed tab button, `:100` "Favourites",
  `:112` "Browse", `:129` "View available aircraft to download", `:137` "Updates",
  `:146` `SearchButton`, `:178` "Enter text to search aircraft names and descriptions."

The downloads/favourites/updates tabs (`:100`, `:112`, `:129`, `:137`) all depend on
network catalogues and on-demand install — see §6.

### 1.3 Location page (Verified)

`src/GUI/qml/LocationAirportView.qml`:

- `:49` "Click here to select a runway or parking position, and drag to pan."
- `:136` "Runway", `:215` "from the threshold", `:282` "Pad", `:330` "Parking"

`src/GUI/qml/Location.qml` instantiates `LocationAirportView` `:74`,
`LocationNavaidView` `:81`, `LocationCarrierView` `:88`.
Location.qml itself contains **no** `setArg` calls — all argument emission is in C++
(`LocationController`), see §2.3.

### 1.4 Environment page (Verified)

`src/GUI/qml/Environment.qml`:

- `:48` `readonly property var args: ["", "dawn", "morning", "noon", "afternoon", …]`
- `:39` `id: timeOfDay`; `:32` `id: timeOfDaySettings`
- `:87` `_config.setArg("start-date-gmt", timeString)` (custom time)
- `:89` `_config.setArg("start-date-sys", timeString)`
- `:92` `_config.setArg("timeofday", timeOfDay.args[timeOfDay.selectedIndex])`
- `:104` `id: advancedWeather`; `:169` `setProperty("/nasal/local_weather/enabled", …)`
- `:118` `option: "real-weather-fetch"`, `:119` `setting: "fetch-metar"`
- `:131` `setting: "weather-scenario"`; `:191` `setArg("metar", customMETAR.value)`;
  `:194` `setArg("metar", _weatherScenarios.metarForItem(index))`
- `:202` `setProperty("/environment/weather-scenario", …)`

### 1.5 Settings page (Verified)

`src/GUI/qml/Settings.qml` option/setting pairs:

| line | key | notes |
|---|---|---|
| `:124` | `start-paused` | |
| `:136`–`:137` | `auto-coordination` | option + setting |
| `:147`/`:207` | `console` | |
| `:156` | `enable-sentry` | |
| `:166`/`:209` | `develop` / `developer` | |
| `:202`/`:211` | `restart-launcher` | |
| `:210` | `language` | |
| `:243` | multiplayer `enabled` | |
| `:256`–`:266` | `callsign` | `setArg`? verified as setting `:266` |
| `:281` | `server` | MP server choice |
| `:291` | `setValueForKey("mpSettings","mp-server", …)` | |
| `:319` | `custom-server` | |
| `:335`–`:336` | `/sim/multiplay/txhost`, `/sim/multiplay/txport` | properties |
| `:343`/`:352` | txhost / txport (server-list branch) | |
| `:390`/`:408`/`:419`/`:433` | TerraSync keys | |
| `:462`/`:465` | `/sim/terrasync/dns-server` | |
| `:490` | `fullscreen` | |
| `:508`/`:518`/`:528`/`:531` | `window-size` … `setArg("geometry", …)` | |
| `:555` | `aa` | |
| `:567` | `texture-compression` | |
| `:582`–`:583` | `/sim/rendering/multi-sample-buffers`, `multi-samples` | |
| `:586` | `/sim/rendering/texture-cache/cache-enabled` | |
| `:599` | `extra-args` | raw additional argv |

### 1.6 Minimal first-flight set (Inferred, from the above)

Required for "pick something and fly":

1. aircraft (set-file stem) — §2.2
2. airport ident, optionally runway/parking — §2.3

Strongly recommended because each is a single cheap argument and removing it makes the
browser build look broken:

3. `--timeofday` (default is already `"noon"`, see §2.1, so this is optional)
4. `--geometry` / `--fullscreen` (canvas sizing)

Out of scope for v1: multiplayer (`Settings.qml:243`+), TerraSync
(`:390`+), download-on-demand aircraft (`AircraftList.qml:129`), catalogue updates
(`:137`), Sentry (`:156`), language (`:210`).

---

## 2. How launcher choices reach the simulation

### 2.1 Option table and parser (Verified)

`src/Main/options.cxx`:

- `:1832`–`:1840` documents the table columns
  (`option / param_type / type / property / b_param / s_param / func`).
- Table entries used here:
  - `:1865` `language`
  - `:1871` `airport`; `:1872` `runway`; `:1873` `vor`; `:1874` `vor-frequency`;
    `:1875` `ndb`; `:1876` `ndb-frequency`; `:1877` `carrier`;
    `:1878` `carrier-position`; `:1879` `fix`; `:1880` `tacan`;
    `:1881` `offset-distance`
  - `:1882` `offset-azimuth` → `/sim/presets/offset-azimuth-deg`
  - `:1883` `lon`; `:1884` `lat`; `:1885` `altitude`; `:1892` `vc`; `:1893` `mach`;
    `:1894` `heading`; `:1897` `glideslope`
  - `:1900` `fg-scenery` (`OPTION_MULTI`); `:1907` `fdm` → `/sim/flight-model`;
    `:1909` `aircraft-dir`; `:1910` `state`
  - `:1917` `in-air`; `:1921` `fov`; `:1928` `download-dir`; `:1931` `geometry`
  - `:1935` `timeofday` **default `"noon"`**; `:1936` `time-offset`;
    `:1937` `time-match-real`; `:1938` `time-match-local`;
    `:1939` `start-date-sys`; `:1940` `start-date-lat`; `:1941` `start-date-gmt`
  - `:1988` `flight-plan` → `/autopilot/route-manager/file-path`
  - `:1989` `config`; `:1990` `addon`; `:1991` `data`; `:1992` `aircraft` →
    `/sim/aircraft`; `:1993` `vehicle`
  - `:1997`/`:1998` `nav1`/`nav2`; `:1999`–`:2001` `adf`/`adf1`/`adf2`
  - `:2006`/`:2007` `parking-id`/`parkpos`
  - `:2013` `prop` (`OPT_FUNC | OPTION_MULTI`, handler `fgOptSetProperty`)
- `:2762` `Options::parseOption`. `:2785` the `--prop:` branch: if the raw string has
  no `=`, it errors with `"malformed property option: "`.
- `:2869` `Options::addOption`. `:2889`–`:2891` unknown key →
  `flightgear::modalMessageBox("Unknown option", "Unknown command-line option: " + key)`
  and returns `FG_OPTIONS_ERROR`. `:2895` duplicate non-multi option →
  `SG_WARN "multiple values forbidden for option:"` and the *new* value is ignored.
- `:3046` `Options::processOptions`. `:3150`–`:3185` TerraSync/scenery-path fixup;
  `:3187`–`:3195` the `g_load_tape_aircraft` override of `/sim/aircraft`.

Generic syntax: `--name=value` or `--name value`; properties are
`--prop:[<type>:]<path>=<value>` (type prefix optional, one of `s d f l i b`;
comment at `:1544`).

### 2.2 Aircraft (Verified)

- `src/Main/options.cxx:2647` — when `aircraft-dir` is set, the directory is resolved
  and appended to the allowed read paths: `globals->append_read_allowed_paths(realAircraftPath)`
  (`:2650`).
- `src/Main/options.cxx:2661` — `if (isOptionSet("state"))` sets `/sim/aircraft-state`.
- `src/Main/fg_init.cxx:223` `haveExplicitAircraft()`:
  `setFile = SGPath::fromUtf8(aircraftDir) / (aircraft + "-set.xml")`, returns
  `setFile.exists()`.
- `src/Main/fg_init.cxx:195`–`:300` is the explicit-directory branch of `loadAircraft()`;
  hit logs `"found aircraft in dir: "`, then `checkAircraftMinVersion()`,
  `checkAircraftDirName()`, `applyInitialState()` at `:271`, and **returns before** the
  package cache scan.
- `:947`–`:953` — on-demand aircraft install is compiled out (`#if 0`), producing
  `fatalMessageBoxWithoutExit("Aircraft not installed", …)` if reached.

### 2.3 Airport / runway / parking / navaid / carrier (Verified)

`src/GUI/LocationController.cxx` is where the Location page turns into arguments:

- `:987` `setArg("airport", <ident>)`
- `:996` `setArg("parking-id", "AVAILABLE")` when the active runway is requested via
  parking
- `:999` and `:1013` `setArg("runway", <ident>)`
- `:1006` `setArg("nav1", "<hdg>:<mhz>")`
- `:1017` `setArg("parking-id", <ident>)`
- `:1028`/`:1033`/`:1038`/`:1042` `vor` / `ndb` / `fix` / `tacan`
- `:1050` `setProperty("/sim/presets/navaid-id", …)`
- `:962` `setArg("carrier", …)`, `:973` `setArg("offset-distance", …)`

Handlers in `src/Main/options.cxx`:

- `:1487` `fgOptAirport` — uppercases and sets `/sim/presets/airport-id`, then
  `/sim/presets/airport-requested = true`.
- `:1495` `fgOptRunway` — `/sim/presets/runway` + `runway-requested = true`.
- `:773` `fgOptParkpos` — `/sim/presets/parkpos` + `parking-requested = true`.
- `:758` `fgOptCarrier`, `:766` `fgOptCarrierPos`, `:781` `fgOptFIX`,
  `:742` `fgOptVOR`, `:750` `fgOptNDB`, `:807` `fgOptTACAN`.
- `:924` `fgOptFgScenery`, `:709` `fgOptAddon`, `:727` `fgOptAdditionalDataDir`
  (nonexistent dir → `fatalMessageBoxWithoutExit("FlightGear", "Data path not found: …")`).
- `:1255` `fgOptMetar`, `:1449` `fgOptLivery`, `:1458` `fgOptScenario`,
  `:1808` `fgOptInAir`.

Resolution order in `src/Main/positioninit.cxx`: the launcher's
`location-apt-runway` default is `"ACTIVE"` (`LauncherController.cxx:331`,
`LocationController.cxx:650`), which maps to *no* `--runway`; `:616`–`:621` then
clears `rwy_no` so the active runway is picked by wind. Omitting `--runway` is
therefore the correct "ACTIVE" encoding.

---

## 3. Aircraft set-file contract (Verified)

`src/GUI/LocalAircraftCache.hxx:24`–`:89` defines `struct AircraftItem`; fields:
`path` `:60`, `pathModTime` `:61`, `excluded` `:62`, `authors`, `ratings[4]`,
`variantOf`, `variants`, `usesHeliports`, `usesSeaports`, `previews` (`QList<QUrl>`),
`isPrimary`, `thumbnailPath`, `declaredCompatible`, `tags`, `needsMaintenance`,
`homepageUrl`, `wikipediaUrl`, `status()`.

`src/GUI/LocalAircraftCache.cxx:48` `AircraftItem::initFromFile(QDir dir, QString filePath)`:

- `:60` `path = filePath`; `:61` `pathModTime`
- `:62` `sim/exclude-from-gui` → aircraft excluded
- no `<sim>` element → `qWarning() << "-set.xml has no <sim> element"`
- `sim/description` → display name; `sim/author`; `sim/rating` (4 sub-values)
- `:79`–`:81` `sim/long-description` → tooltip `.simplified()`
- `:84`–`:85` `sim/variant-of` (else `isPrimary = true`)
- `:90`–`:91` `sim/primary-set`
- `:94`–`:111` `sim/tags/tag` → `helicopter`, `seaplane`/`floats`, `needs-maintenance`
- `:113`–`:135` `sim/previews/preview/path`; `:124`–`:125` strips the
  `Aircraft/<dirname>/` prefix; `:130` `QFile::exists` check, else
  `qWarning() << "Missing local preview file"`
- `:140`–`:141` fallback `sim/thumbnail`; `:143` final fallback `"thumbnail.jpg"`
- serialization: `:216` `fileName()`, `:223` `>> path >> pathModTime >> excluded`,
  `:230` `>> previews`, `:231` `>> thumbnailPath`, `:235` `>> tags`

The staged UFO in `/root/fgdata-sparse/Aircraft/ufo/` has a `ufo-set.xml` with
`<sim>` `:4`, `<flight-model>ufo</flight-model>` `:49`, `<sound>` `:51`–`:53`,
`<model>` `:60`–`:80`, `<view n="0">` `:92`, `<view n="100">` `:102`+, but **no
`<splash>` and no `previews`/`thumbnail`** — so the browser manifest must supply a
thumbnail per aircraft rather than read it from the set file.

---

## 4. Airport / runway metadata a start needs

### 4.1 Lookup path (Verified)

- `src/Airports/airport.hxx:301`/`:307` `FGAirport::getByIdent` / `findByIdent`.
- `src/Airports/airport.cxx` `findByIdent` uses an `airportCache` and falls back to
  `FGPositioned::findFirstWithIdent(aIdent, &PortsFilter())`, caching misses.
- `src/Airports/airport.cxx:194` `getRunwayByIdent`; `:207` throws
  `sg_range_exception("unknown runway … at airport:…")`; `:216` the helipad variant.
- `src/Airports/airport.cxx:223` `findBestRunwayForHeading` (used for ACTIVE runway).
- `src/Main/positioninit.cxx`: `fgSetPosFromAirportIDandRwy` `:219`; the
  "no such runway" path emits a modal `"Runway not available"` when `rwy_req`, else
  logs and uses the default runway.
- Default fallback airport coordinates `:700`–`:702` are hard-coded KSFO
  (`-122.374843/37.619002`) with an `SG_ALERT` when the configured default is unknown.
- `finalizeMetar()` `:730` can wait for a METAR fetch (timeout property
  `/sim/startup/metar-fetch-timeout-msec`, default 6000 ms) purely to choose a runway
  from wind.

### 4.2 apt.dat sizing (Verified)

- `src/Airports/apt_loader.cxx:68` `readAptDatFile(...)` via `sg_gzifstream`; a failure
  to open throws `sg_io_exception` with `"Cannot open file '…'"`; the two-line
  header is validated (`I`/`A` + version) else `sg_format_exception`.
- Row dispatch `:261` (code 10, v810 runway), `:264` (100, v850 runway),
  `:267` (101, water runway), `:270` (102, helipad), `:319` (130).
- Airport rows `1`/`16`/`17` need ≥6 fields with `tokens[4]` as the ident;
  duplicates are skipped with `"skipping airport … (already defined earlier)"`.
- `src/Navaids/NavDataCache.cxx:1226`–`:1241` `findDatFiles()` is the measurement
  point: it accumulates `result.totalSize += f.path.sizeInBytes()` into
  `datFilesInfo[datFileType]`.
- `src/Navaids/NavDataCache.hxx:103`–`:110` `enum RebuildPhase`:
  `REBUILD_READING_APT_DAT_FILES`, `REBUILD_LOADING_AIRPORTS`, `REBUILD_NAVAIDS`,
  `REBUILD_FIXES`, `REBUILD_POIS`, `REBUILD_DONE`.
  `src/Main/fg_init.cxx:990` maps these to splash idents
  (`"loading-nav-dat"`, `"navdata-reading-apt-dat-files"`, …), so a browser launcher
  can surface the same progress strings.

Measured from the actual fgdata artifact
(`https://gitlab.com/flightgear/fgdata/-/raw/next/Airports/apt.dat.gz`):

- compressed **26,840,615 bytes** (~25.6 MiB), `content-type: application/octet-stream`
- inflated **106,176,858 bytes** (~101 MiB), ratio ≈3.96×
- header: `1000 Version - data cycle 2013.10, build 20131335, metadata AptXP1000`
- **34,074** airport rows

`/root/fgdata-sparse` (3.2 MB) contains only `.git/` and `Aircraft/` — no
`Airports/`, `Navaids/`, `Scenery/`, `GUI/`, and **no `defaults.xml`**. The browser
build must stage all of those; `src/GUI/DefaultAircraftLocator.cxx:17` requires
`<fg-root>/defaults.xml` and `:27` requires a `/sim` node in it, and `:40` reads
`/sim/presets/airport-id` as the default airport.

---

## 5. HTML/JS launcher design

### 5.1 Reused idioms from `wasm/m3/index.html` (Verified)

- CSS variables and page chrome: `:7`–`:8` palette (`--bg/--panel/--line/--ink/--dim/
  --green/--red/--blue/--mono`), `:12` `.bar`, `:16` `#status` pill with
  `:18` `.ok` / `.bad` states, `:22` `#log`, `:28` `#boot`, `:31`–`:32` progress bar.
- DOM: `:39` `<span id="status">booting</span>`, `:42` `<canvas id="canvas">`,
  `:43` `<div id="lines">`, `:45` `#boot-overlay`.
- JS helpers: `:60` `log(text, cls)`, `:67` `progress(fraction, label)`.
- Asset streaming: `:112` `const CACHE_NAME = 'fg-assets-v1'`; `:114`–`:144`
  `installAssets(mod, manifest)` → `caches.open` `:119`, `cache.match(url)` `:128`,
  network fallback with `res.ok` check `:132`–`:134`, `cache.put` `:136`,
  `FS.writeFile('/assets/' + file, bytes)` `:139`, progress
  `0.55 + 0.4 * (done / manifest.files.length)` `:142`.
- Boot sequence: `:146`–`:172` `startApplication()`; `:148` `await FGModule({canvas,
  print, printErr, locateFile})`; `:155` `progress(0.5, 'loading assets')`;
  `:156` `let manifest = { files: [] }`; `:158` `fetch('assets.json')`;
  `:160` `log('no assets.json; expecting preloaded assets', 'err')`;
  `:165` `await installAssets(mod, manifest)`; `:167` `progress(0.98, 'starting')`;
  `:168` hide overlay; `:169`–`:170` status `running`/`ok`; **`:171` `mod.callMain([])`**.
- `wasm/m4/index.html` is line-for-line the same and also calls `mod.callMain([])` at
  `:171`.

So today the launcher surface does not exist: both pages boot with an empty argv and
the sim falls back to `defaults.xml` / the ufo. Those two call sites are what the
launcher replaces.

### 5.2 Design (Inferred)

**Decision: pass arguments through `mod.callMain(argv)`, not by pre-writing
property files.** Reasons:

1. The verified parser (§2.1) already accepts exactly the argv shape the Qt launcher
   produces, so there is no second implementation to keep in sync.
2. `--prop:` has its own type-prefixed grammar (`options.cxx:1544`, `:2785`), which a
   file-based approach would have to re-emit as raw properties and would bypass
   argument-order semantics (notably `ExtraArgs` overriding launcher args).
3. Unknown keys hit `modalMessageBox` (`:2889`), so keeping one argv producer means
   one place to validate keys — the manifest — instead of two.

`argv[0]` must be something (e.g. `"--launcher-ui"` or `"fgfs"`); everything after is
built from the launcher state.

Argument builders mirroring the Qt launcher's shapes:

```
--aircraft=<stem>            # e.g. "ufo"
--aircraft-dir=/assets/Aircraft/ufo
--airport=<ICAO_UPPER>
[--runway=<IDENT_UPPER>]     # omitted ⇒ ACTIVE runway chosen by wind
[--parking-id=<IDENT>|AVAILABLE]
--timeofday=<dawn|morning|noon|afternoon|dusk|evening|midnight>
[--start-date-gmt=<ISO>]
--geometry=<WxH>[+x+y]
--prop:/sim/...=value
```

Rules that come straight from the verified code:

- Uppercase `--airport`/`--runway` (`options.cxx:1489`, `:1497`) *and* the extent of
  the fallback behaviour if the ident is wrong (`positioninit.cxx` "Runway not
  available" modal). The wasm stub must convert modals into `#lines` output instead
  of blocking (§6.4).
- Do not also set `/sim/presets/airport-id` via `--prop:`; `fgOptAirport` does it and
  also sets `airport-requested`, which `positioninit` needs.
- Passing `--aircraft-dir` with a valid path skips the aircraft scan entirely
  (`fg_init.cxx:223`, `:195`–`:300`), which is what we want: no `/sim/startup/path-cache`
  rebuild on every boot.
- Empty argv fields must be omitted, never passed as `--key=`: an empty value is legal
  for `prop` but not meaningful for `airport`/`runway`.

### 5.3 Manifest schema (Inferred; field names chosen to match §3)

`assets.json` already exists for binary assets (`m3/index.html:158`). The launcher needs
a second, small JSON index — call it `launcher.json` — because aircraft entries must
carry UI metadata that is *not* in `assets.json`.

```json
{
  "aircraft": [
    {
      "id": "ufo",                        // set-file stem: matches <id>-set.xml
      "name": "UFO",                      // display; sim/description
      "setXml": "Aircraft/ufo/ufo-set.xml",
      "thumbnail": "thumbs/ufo.jpg",      // synthesized in CI: set file has none
      "bytes": 0                          // sum of staged files; 0 = preloaded
    }
  ],
  "airports": {
    "index": "airports.json",             // prebuilt apt.dat extract
    "count": 34074
  },
  "defaults": { "airport": "KSFO", "aircraft": "ufo" }
}
```

The four required per-aircraft fields requested by the task are exactly
`id, name, setXml, thumbnail`, plus `bytes` for the progress bar; the set-file
contract in §3 maps `id`→stem, `name`→`sim/description`, `setXml`→`<sim>` document,
`thumbnail`→the value `LocalAircraftCache.cxx:143` would otherwise default to.

Airports list: prebuilt at CI time from `apt.dat.gz` (26.8 MB compressed), reduced to
`{ident, name, lat, lon, runways:[…], helipads:[…]}`. 34,074 rows of that shape are
~3–5 MB of JSON, i.e. smaller than apt.dat and directly searchable (§6.2).

### 5.4 Selection → argv → `callMain`

```
click "Fly"
  → state = {aircraftId, airport, runway?, parking?}
  → argv = ["fgfs"].concat(buildArgs(state))       // §5.2
  → localStorage.setItem('fg-launcher-state', JSON.stringify(state))
  → mod.callMain(argv)                              // replaces m3/index.html:171
```

Everything before `callMain` stays as in `m3/index.html:146`–`:170`; the earlier
`progress()` fractions (0.05 / 0.5 / 0.55–0.95 / 0.98) are unchanged, and the
launcher UI occupies the overlay (`#boot-overlay`) rather than a new full page, so the
first frame is not delayed by a second document load.

---

## 6. What breaks versus the Qt launcher, and replacements

### 6.1 Settings persistence (Verified)

- `src/GUI/SettingsWrapper.hxx:16` `getQSettings()`, `:19` `createQSettings()`
  (`#include <QSettings>` `:9`, `namespace flightgear` `:12`, doc comment `:13`–`:15`);
  the only implementation is `src/GUI/QtLauncher.cxx:505` and `:516`, using
  `QSettings::IniFormat, QSettings::UserScope` and the fixed name
  `"FlightGear_" FLIGHTGEAR_MAJOR_MINOR_VERSION`.
- `src/GUI/QtLauncher.cxx:486`–`:500` `initQSettings()` points `QSettings::setPath`
  at `fgHome` (i.e. `FG_HOME`); `:425` and `:473` call it.
- `src/GUI/LaunchConfig.cxx:225`–`:236` `saveConfigToINI()` and `:237`–`:247`
  `loadConfigFromINI()` — comments `:227`/`:239` say "inside FG_HOME".
- `:248`/`:258` `saveConfigToFile`/`loadConfigFromFile` use the registered binary
  format `"fglaunch"` (`:53`–`:54`, read/write funcs `:23`/`:38`).
- `src/GUI/LauncherController.cxx:309`–`:341` `initialRestoreSettings()`,
  `:346`–`:356` `saveSettings()`, `:359`–`:392` `collectAircraftArgs()`,
  `:412`+ `doRun()` → `m_config->reset(); m_config->collect();` `:416`–`:417`,
  `m_config->applyToOptions()` `:449`.
- Individual keys read/written through `getValueForKey`/`setValueForKey`
  (`LaunchConfig.cxx:267`, `:290`), e.g. `selected-aircraft`
  (`LauncherController.cxx:396`), `recent-locations` (`:1211`; loader `:124`),
  `download-dir` (`:427`, `:617`).

**Breakage:** wasm has no persistent `FG_HOME`; there is no `$HOME` to write an INI
into, and no `QProcess` to relaunch with (`restartTheApp()` in
`src/GUI/QtLauncher.cxx:547` spawns `qApp->applicationFilePath()`).

**Replacement:** serialize the same `{aircraft, airport, runway, parking, timeofday,
geometry}` record into `localStorage` (single key, <10 KB) or IndexedDB if we later
add history lists. The `Arg` model
(`LaunchConfig.cxx:65` `reset`, `:70` `applyToOptions`, `:108` `setArg`,
`:118` `setProperty`, `:123` `setEnableDisableOption`) should be re-implemented in
~60 lines of JS; `applyToOptions`' job is simply to emit `--name=value` and
`--prop:path=value`, which `buildArgs` (§5.2) already does. No `fglaunch` binary
format is needed.

### 6.2 Airport search (Verified)

- `src/GUI/AirportListModel.cxx:22` `setSearchTerm`; `:50` `requery()`;
  `:65` refuses searches shorter than 3 characters
  (`"AirportListModel::requery: search term too short"`);
  `:72` `flightgear::NavDataCache::instance()->searchAirports(_searchTerm, _data, …)`.
- `src/Navaids/NavDataCache.hxx:229` `searchAirports(query, results, minType, maxType)`,
  with `struct AirportDesc` (`:215`–`:227`: `name`, `icao`, `id`, `type`).
- `:100`/`:113` recent-airport load/save via `PathListModel` (`PathListModel.cxx:65`
  `readEnabledPaths`, QSettings-backed).

**Breakage:** there is no nav database until the first `NavDataCache` rebuild
completes, and the rebuild is exactly the slow part
(`fg_init.cxx:990`+ phases; measured apt.dat is 106 MB inflated).
A launcher that opens *before* the sim starts has nothing to query.

**Replacement:** ship the CI-generated `airports.json` (§5.3) and do substring
matching in JS over 34,074 rows — trivially fast, and it works before `callMain`.
Recent-airport history goes in the same `localStorage` record.

### 6.3 Aircraft discovery / download-on-demand (Verified)

- `src/GUI/LocalAircraftCache.cxx` requires the on-disk `*-set.xml` plus a real
  preview file (`:130`) or falls back to `thumbnail.jpg` (`:143`).
- `src/GUI/LauncherController.cxx:559`/`:567` — `canFly()` requires
  `status == LocalAircraftCache::PackageInstalled`.
- Hangar install path is compiled out (`src/Main/fg_init.cxx:947`–`:953`).
- Add-on/staging directories are passed as `--addon` / `--fg-scenery` / `--fg-aircraft`
  (`AddOnsController.cxx:363`, `:368`/`:374`, `:393`).

**Breakage:** no package manager, no updates (`AircraftList.qml:137`), no "Browse"
tab (`:129`), and no `PackageInstalled` state to gate `canFly()` on.

**Replacement:** CI stages a fixed set of plain aircraft directories under
`assets/Aircraft/<id>/`, each with its `*-set.xml` model/sound/panel tree, and the
manifest's `aircraft[]` array *is* the "installed" list. Gate the Fly button on
`launcher.json` membership instead of `LocalAircraftCache`.

### 6.4 Error paths (Verified)

`flightgear::modalMessageBox` / `fatalMessageBoxWithoutExit` /
`fatalMessageBoxThenExit` are declared in `src/GUI/MessageBox.hxx:29`, `:33`, `:39`
and implemented in `MessageBox.cxx` (e.g. `:217`). They are called from:

- `src/Main/options.cxx:2889` — unknown option
- `src/Main/fg_init.cxx` — minimum-version and directory-name checks
  (`checkAircraftMinVersion` / `checkAircraftDirName`, called at `:268`–`:269`
  and `:353`–`:354`)
- `src/Main/positioninit.cxx` — "Runway not available"
- `src/MultiPlayer`/`Options` misc paths

**Breakage:** these block the sim waiting for a Qt dialog.

**Replacement:** in the wasm build they must be stubbed to append to `#lines`
(`m3/index.html:60` `log`) and, for fatal variants, set the status pill to `bad`
(`:18`) and rethrow so the existing `.catch` at `:175`–`:180` reports it. This matches
the constraint that post-`callMain` errors must not throw out of the module.

### 6.5 Other Qt-only facilities

- `restartTheApp()` (`src/GUI/QtLauncher.cxx:547`, `QProcess` at `:580`,
  `startDetached` at `:564`/`:567`) — used for download-dir changes
  (`LauncherController.cxx:617`). Not available; a browser launcher simply does not
  offer "change data directory" in v1.
- `initQSettings`-driven window geometry (`Settings.qml:508`+) has no meaning in a
  canvas; keep `--geometry` only as the hint the sim reads
  (`options.cxx:1931` → `fgOptGeometry`).
- Sentry (`Settings.qml:156` `enable-sentry`) is not wired in wasm.
- Language (`Settings.qml:210` / `options.cxx:1865`) — *not verified* whether
  translations are staged for the browser build.

---

## 7. Recommendation

Ship a **single-page launcher rendered into the existing `#boot-overlay`** of
`wasm/m3/index.html`, with:

1. `launcher.json` fetched before `FGModule()` resolves, so the aircraft/airport lists
   are populated while the wasm binary is still downloading.
2. Aircraft selector driven by `launcher.json` → `--aircraft=<id> --aircraft-dir=…`
   (bypasses the aircraft cache scan).
3. Airport selector with JS substring search over the CI-generated `airports.json`
   → `--airport=<UPPER>`; runway/parking are optional dropdowns that emit
   `--runway`/`--parking-id` and are omitted for "ACTIVE".
4. Time-of-day dropdown → `--timeofday=<arg>` using exactly the QML list
   (`Environment.qml:48`); default `noon` is fine to pass explicitly.
5. Args assembled as an argv array and handed to `mod.callMain(argv)` at the point
   where the two existing pages call `mod.callMain([])`
   (`wasm/m3/index.html:171`, `wasm/m4/index.html:171`).
6. `localStorage` state persistence, no INI, no `.fglaunch` binary.
7. Modal stubs that write to `#lines` instead of blocking.

Known risk to call out in the handoff: `finalizeMetar()`
(`src/Main/positioninit.cxx:730`) can stall up to 6 s choosing the ACTIVE runway when
no `--runway` is given. Mitigations, in order of preference: (a) let the UI show a
"choosing runway" status using the splash idents from `fg_init.cxx:990`; (b) pass an
explicit runway; (c) set `/sim/startup/metar-fetch-timeout-msec` low.

Second risk: first-run `NavDataCache` rebuild is the dominant startup cost. The
launcher should reuse the existing `progress()` fractions and show
`navdata-reading-apt-dat-files` etc. rather than appearing hung.

## 8. Proposed implementation files

| file | purpose |
|---|---|
| `wasm/m4/launcher.js` | state model, `buildArgs()`, `localStorage` persistence, airport/aircraft filtering |
| `wasm/m4/launcher.html` (or edits to `wasm/m4/index.html`) | launcher DOM inside `#boot-overlay`; keeps the `m3` palette/`log`/`progress` helpers |
| `wasm/tools/gen-launcher-json.py` (or `.mjs`) | CI: scan staged `Aircraft/*/​*-set.xml`, read `sim/description`, emit `launcher.json`; synthesize thumbnails where the set file has none |
| `wasm/tools/gen-airports-json.py` | CI: parse `apt.dat.gz` rows 1/16/17/10/100/101/102 → `airports.json` |
| `wasm/modal-stub.cxx` (or a patch under `wasm/patches/`) | replace `MessageBox` entry points (`src/GUI/MessageBox.hxx:29`/`:33`/`:39`) with `#lines` logging |
| `wasm/m4/CMakeLists.txt` / build script edit | add the two generated JSONs to the staged asset set so `assets.json` stays accurate |

Files **not** to port: everything in `src/GUI` that the wasm build cannot host
(`fglauncher`, `fgqmlui`, all 109 `.qml` files, 12,339 lines under `src/GUI/qml/`).

## 9. Not verified

- The exact `src/Main/fg_init.cxx` line numbers for the `checkAircraftMinVersion` /
  `checkAircraftDirName` definitions (calls at `:268`–`:269`, `:353`–`:354` were read;
  the function bodies were located but the numbers were not re-confirmed at write time).
- Whether `src/GUI/MessageBox.cxx` is currently compiled in the wasm build at all —
  the call sites are live, but the stub strategy depends on the link step, which was
  not run.
- Translation (`Translations`) availability for `--language` in the browser build.
- The precise `Options::processOptions` line where `/sim/presets/*` values are copied
  into `/sim/startup/options` (the ordering was confirmed; the exact line was not).
- Any measurement of `nav.dat` / `fix.dat` sizes (only `apt.dat` was measured).
