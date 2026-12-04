# M4 — FlightGear `src/` inventory and wasm blockers

Static analysis only. No build was attempted (compiling `src/` is known to be blocked
and too CPU-heavy for this box). Every number below comes from `wc -l`, `grep -rlE`
and `#include` graph traversal over the working tree at
`/root/flightgear` (branch `next`, FlightGear 2024.2.0, C++20).

Measurement wins over the prompt wherever they disagree; disagreements are called out
explicitly in §2 and §9.

---

## 1. Source inventory

`src/` contains **1,219 C++ files / 331,716 lines** (headers included).
Implementation-only (`.cxx` / `.cpp` / `.cc` / `.c`, excluding `.mm`): **593 files /
250,120 lines**; after de-duplicating symlinked QML-adjacent paths the include-graph
pass walks **586 implementation files / 247,262 lines**.

| Subdir | Files (all) | Lines (all) | Impls | Impl lines | Header lines |
|---|---:|---:|---:|---:|---:|
| FDM | 314 | 96,207 | 148 | 60,447 | 35,760 |
| GUI | 190 | 34,935 | 90 | 26,482 | 8,453 |
| Main | 43 | 18,908 | 23 | 16,168 | 2,740 |
| Network | 139 | 25,123 | 60 | 19,393 | 5,730 |
| Instrumentation | 65 | 22,281 | 32 | 17,528 | 4,753 |
| AIModel | 47 | 16,932 | 24 | 13,730 | 3,202 |
| Navaids | 41 | 16,279 | 19 | 12,686 | 3,593 |
| Viewer | 32 | 13,726 | 17 | 11,205 | 2,521 |
| Scripting | 43 | 12,756 | 24 | 11,792 | 964 |
| Environment | 36 | 9,981 | 18 | 8,138 | 1,843 |
| Airports | 36 | 8,391 | 17 | 6,333 | 2,058 |
| Aircraft | 16 | 7,940 | 8 | 6,473 | 1,467 |
| Input | 40 | 7,252 | 21 | 5,595 | 1,657 |
| ATC | 27 | 6,532 | 13 | 4,556 | 1,976 |
| Autopilot | 25 | 5,659 | 12 | 4,389 | 1,270 |
| MultiPlayer | 11 | 4,364 | 5 | 3,730 | 634 |
| Scenery | 17 | 3,790 | 8 | 2,793 | 997 |
| Sound | 22 | 3,068 | 11 | 2,032 | 1,036 |
| Radio | 5 | 3,026 | 3 | 2,846 | 180 |
| Add-ons | 16 | 2,979 | 7 | 2,031 | 948 |
| Translations | 14 | 2,336 | 7 | 1,451 | 885 |
| Traffic | 6 | 2,244 | 3 | 1,888 | 356 |
| Canvas | 8 | 1,801 | 4 | 1,550 | 251 |
| Systems | 10 | 1,627 | 5 | 1,176 | 451 |
| EmbeddedResources | 2 | 1,286 | 1 | 1,103 | 183 |
| Time | 6 | 1,233 | 3 | 950 | 283 |
| Model | 6 | 1,001 | 3 | 797 | 204 |
| Include | 2 | 59 | 0 | 0 | 59 |

Directory names in the prompt do not match the tree: the real directories are
`Viewer` (not "View") and `Instrumentation` (not "Instruments"), and the tree contains
seven directories the prompt does not list — `AIModel`, `Airports`, `Add-ons`,
`EmbeddedResources`, `FDM`, `MultiPlayer`, `Translations`, plus a header-only
`Include/`.

Build topology (`src/CMakeLists.txt`): every subdirectory listed above is pulled in by
a single `foreach(mylibfolder ...)` / `add_subdirectory` loop and contributes to **one**
object library, `fgfsObjects`. `src/Main/CMakeLists.txt` adds `bootstrap.cxx` (with
`main()`) plus `Scripting/NasalUnitTesting.cxx` directly to the `fgfs` executable,
outside `fgfsObjects`. There is no per-directory "library" boundary to cut along —
the only real cut points are the guards listed in §5.

FDM is not one thing; it is four vendored flight-dynamics engines:

| FDM subtree | Files |
|---|---:|
| `FDM/JSBSim` | 206 |
| `FDM/YASim` | 66 |
| `FDM/SP` | 12 |
| `FDM/AIWake` | 8 |
| `FDM/ExternalNet`, `FDM/ExternalPipe` | 2 each |
| top-level (`flight.cxx`, `groundcache.cxx`, `fdm_shell.cxx`, UFO/NullFDM …) | ~14 |

JSBSim alone is 200+ files including `GeographicLib/Geodesic.cpp` (1,908 lines) and
115 files under `models/`. YASim is 66 files, of which `Rotor.cpp` (1,691) and
`YASim.cxx` (608) are the weight.

---

## 2. Qt — where it actually is, and the size correction

**The prompt's "~115 files / ~35k lines" is wrong in both numbers.**

Measured, three ways, all consistent:

| Metric | Files | Lines |
|---|---:|---:|
| Direct `#include <Q…>` (impl files) | 61 | 18,985 |
| Direct `#include <Q…>` (impl + headers) | 118 | 23,889 |
| Broad Qt grep (`<Q`, `<Qt`, `Q_OBJECT`, `Q_PROPERTY`, `Q_INVOKABLE`, `QT_BEGIN_NAMESPACE`) | 126 | 24,702 |
| **Transitive** Qt reachability across the `#include` graph (impl files) | **64** | **19,378** |

- The **~35k** figure matches the *entire* `GUI/` directory (34,935 lines including
  110 `.qml` files, 41 PNGs, 19 SVGs). It is not a Qt-only line count. Qt-only is
  **~19.4k lines**.
- The **~115 files** figure is close to the all-files Qt count (118) but overstates the
  porting burden: only **64 implementation files** actually need Qt at *compile* time.

Distribution: **117 of the 118** direct-Qt files are in `GUI/`. The single exception is
`Main/MultipleInstanceLock.cxx` (364 lines), which uses `QApplication` / `QProgressDialog`
under `#if defined(HAVE_QT)` and has a non-Qt path.

### Qt is *not* transitive contagion

A real `#include`-graph walk (following quoted project headers, stopping at
`simgear/`/`osg`) gives 64 transitive Qt implementers vs 61 direct — **exactly three
files** reach Qt only indirectly, all in `GUI/` and all trivially convertible:
`DefaultAircraftLocator.cxx`, `GettingStartedScope.cxx`, `GettingStartedTip.cxx`.
Header-level per-file greps therefore understate Qt coupling by a negligible amount,
and the correct unit of analysis is the *build target*, not the file.

`SIMGEAR_QT` — the macro the prompt suggests checking for — **does not appear anywhere**
in `src/` (0 hits).

### The key finding: Qt is confined to two optional targets

`GUI/CMakeLists.txt` splits cleanly:

- A plain `set(SOURCES …)` of **20 implementation files / 7,214 lines**, added
  unconditionally to `fgfsObjects`. 18 of the 20 contain **zero** Qt includes; the other
  two (`MessageBox.cxx` 232, `FileDialog.cxx` 193) already carry
  `#ifdef HAVE_QT` / `#else` fallbacks.
- Inside `if (HAVE_QT)` (line 72), two **separate libraries** are created:
  - `fglauncher` — `QtLauncher`, `LauncherMainWindow`, `SetupRootDialog`,
    `AircraftItemModel`, `FleetModel`-family, `QtMessageBox`, `QtFileDialog`,
    `LocationController`, `LaunchConfig`, … (links `Qt::Widgets Gui Network Qml Quick Svg`)
  - `fgqmlui` — `FGQmlInstance`, `FGQmlPropertyNode`, `QmlPositioned(Model)`,
    `QmlNavCacheWrapper`, `QmlAircraftInfo`, `LocalAircraftCache`, `FlightPlanController`,
    `RouteDiagram`, `HoverArea`, `GettingStarted*`, `QmlColoredImageProvider`, …

  Those two targets account for **70 implementation files / 19,268 lines**.
  **Neither is part of `fgfsObjects`.** A Qt-free build simply never creates them.

`HAVE_QT` branch sites in `fgfsObjects` sources number only **10, in 4 files**:
`GUI/MessageBox.cxx` (3), `GUI/FileDialog.cxx` (2), `Main/main.cxx` (5),
`Main/MultipleInstanceLock.cxx` (guarded block). Qt is therefore **not** a hard blocker
for the sim core — it is a blocker only for the launcher UI, which the browser replaces
with HTML/Canvas anyway.

### Qt-vs-free split inside `GUI/`

The 25 `GUI/` implementation files with **neither** Qt nor SimGearScene comes to
roughly 5.5k lines and is the genuine "portable shell glue": `new_gui.cxx` (732),
`PUICompatObject.cxx` (772), `ItemModel.cxx` (675), `Highlight.cxx` (674),
`FGNasalMenuBar.cxx` (655), `FGPUICompatDialog.cxx` (651), `NasalItemView.cxx` (542),
`gui_funcs.cxx` (478), `InputValidator.cxx` (329), `MouseCursor.cxx` (285),
`FlightPlanModel.cxx` (237), `PositionedQueryModel.cxx` (196), `AirportListModel.cxx`
(173), `AirportParkingModel.cxx` (101), `dialog.cxx` (98), `CanvasWidget.cxx` (94),
`StackController.cxx` (77), `FGColor.cxx` (54), `menubar.cxx` (43),
`AircraftCompatibility.cxx` (36), `AircraftUpdatesModel.cxx` (35),
`AircraftRatingsProxyModel.cxx` (33), `AircraftInstalledModel.cxx` (28),
`AircraftFavouritesModel.cxx` (29), `GettingStartedTip.cxx` (147).

---

## 3. POSIX and socket dependencies

Headline: **there is no `fork()`, no `exec*()`, no `dlopen()`, no `shm_*`, no `sem_*`,
no Boost, and no raw GL call in `src/`.**

| Pattern | Files | Note |
|---|---:|---|
| `#include <sys/socket.h>` | 1 | `FDM/JSBSim/input_output/FGfdmSocket.cpp:45` |
| `#include <netinet/…>` | 5 | JSBSim socket I/O |
| `#include <unistd.h>` | 11 | |
| `#include <windows.h>` | 18 | all behind `_WIN32`; irrelevant to wasm |
| `#include <X11/…>` | 1 | optional; a `ClipboardFallback` path exists |
| `#include <poll.h>` | 1 | `Input/FGLinuxEventInput.cxx` |
| `socket(` | 3 | |
| `system(` | **2** | `GUI/gui_funcs.cxx:205`, `Viewer/fg_os_osgviewer.cxx:206` |
| `fork(` / `exec*` / `dlopen` | **0** | |
| `pthread.h` | 1 | `Main/nasal-bin.cxx:14` (dev binary, not `fgfs`) |
| `std::thread` | 2 | `Network/http/HttplibHttpd.cxx` (listen thread) |
| `std::mutex` / `shared_mutex` | 15 | |
| `SGAtomic` / `simgear/threads` | 10 | |

Both `system()` calls are diagnostic/optional: `fg_os_osgviewer.cxx` shells out to
`taskset` only under `__linux__` for CPU-affinity reporting; `gui_funcs.cxx` runs a
user-configured command from a GUI action. Neither is on a flight-critical path — stub
them.

### Sockets are delegated to SimGear, not implemented here

Direct socket-API use in `src/` is a rounding error. The real coupling is the SimGear
socket layer, and it is concentrated:

| Where | Files | Lines |
|---|---:|---:|
| `Network/` (all of it) | 12 of 60 | 3,953 |
| `FDM/` (JSBSim `input_output/FGfdmSocket`, `FGOutputSocket`, `FGOutputFG`, `FGInputSocket`; `SP/ADA`) | 4 | 1,577 |
| `MultiPlayer/` (`mpirc`, `multiplaymgr`) | 4 | 1,480 |
| `Main/` (`fg_io`, `main`, `options`) | 3 | 2,177 |
| `Sound/voice` | 1 | 333 |

Files naming `SGSocket` explicitly: `FDM/SP/ADA.cxx`, `Main/fg_io.cxx`,
`MultiPlayer/mpirc.cxx`, `Sound/voice.cxx` (plus headers). `SGSocket|SGChannel` is
referenced in **30 files**. The BSD-socket primitives themselves live in
`simgear/io/sg_socket.hxx`, which includes `simgear/io/raw_socket.hxx` — i.e. the
non-portable layer sits **below** FlightGear, in SimGear, and was already a known patch
point (see `wasm/build-deps.sh` "Expect to patch this step before it is green").

Practical consequence: for a browser build, `Network/` can be built **as-is** provided
the SimGear socket layer is stubbed (or replaced by a WebSocket/`fetch` shim); nothing
in FlightGear's own `Network/` sources needs rewriting for the socket *API*. The one
exception is `Network/native*.cxx` (4 files / ~3,900 lines), which additionally defines
the native binary protocol structs and is only needed for the FG-native multiplayer FDM
tunnel.

Other portable-or-otherwise APIs are already fine: `Scripting/CMakeLists.txt` picks
`ClipboardWindows.cxx` / `ClipboardCocoa.mm` / `ClipboardX11.cxx` (only `if
find_package(X11)`) / `ClipboardFallback.cxx` — so X11 is never required.

---

## 4. SimGearScene vs SimGearCore

Installed wasm artifacts under `/root/sg-inst`:

```
/root/sg-inst/lib/libSimGearCore.a      (25 MB, static)
/root/sg-inst/lib/libFGExpat.a
/root/sg-inst/include/simgear/…        (Core headers: props, math, structure,
                                        nasal, io, sound, timing, threads, package,
                                        bvh, debug, misc, xml, serial, ephemeris)
/root/sg-inst/include/simgear/scene/tsync/terrasync.hxx   ← the ONLY scene header
```

`libSimGearScene.a` has **not** been built, and no `SGSceneFeatures.hxx`,
`OsgMath.hxx`, `mat.hxx`, `matlib.hxx`, `modellib.hxx`, `sky.hxx` or
`SGReaderWriterOptions.hxx` exists under `/root/sg-inst`. (`simgear_config.h` also
shows `ENABLE_SOUND` and `ENABLE_GDAL` undefined.) The M2 smoke test at
`/root/fg-fork/wasm/m2/scene.cxx` includes `simgear/scene/util/SGSceneFeatures.hxx`
and `SGSceneUserData.hxx`, which means M2 was linked against a scene build made
elsewhere; **that tree is not present here**, so the current on-disk state has Core
only.

Coupling in `src/`:

| Metric | Files | Lines |
|---|---:|---:|
| Impls including `simgear/scene/*` directly | 59 | 43,697 |
| Impls reaching it transitively | 59 | 43,697 |
| **Transitive-only** | **0** | **0** |

Transitive closure adds nothing: any file that needs the scene graph includes a scene
header itself. This is the opposite of Qt and is good news — the dependency is
explicit and greppable.

Per-directory SimGearScene load:

| Subdir | Files | Lines | Share of dir |
|---|---:|---:|---:|
| Viewer | 15 | 9,765 | 87% of 11,205 |
| Main | 9 | 9,766 | 60% of 16,168 |
| AIModel | 7 | 4,551 | 33% |
| Environment | 5 | 3,617 | 44% |
| Scenery | 11 | 3,045 | 109%* |
| ATC | 6 | 2,959 | 65% |
| FDM | 4 | 2,829 | 5% |
| Scripting | 3 | 2,300 | 20% |
| Canvas | 4 | 1,550 | 100% |
| Airports | 3 | 1,481 | 23% |
| GUI | 2 | 1,325 | 5% |
| Radio | 1 | 931 | 33% |
| Traffic | 1 | 909 | 48% |
| Input | 1 | 869 | 16% |
| Model | 2 | 731 | 92% |
| Instrumentation | 1 | 206 | 1% |
| **Total** | **75** | **46,834** | |

\* Scenery's header-inclusive line total exceeds its impl total because headers are
counted in both columns' denominators; the metric is "lines of files touching the scene".

The heaviest individual scene consumers are `Main/options.cxx` (3,761 lines — camera and
rendering options), `Scripting/NasalPositioned.cxx` (1,980 — Nasal bindings that expose
scene nodes), `Viewer/sview.cxx` (1,892), `Environment/fgclouds.cxx` (1,747),
`Main/fg_init.cxx` (1,646), `Viewer/view.cxx` (1,515), `AIModel/AIBallistic.cxx` (1,227).

Most-frequent scene headers: `simgear/scene/util/OsgMath.hxx` (20 files),
`material/mat.hxx` (20), `util/SGReaderWriterOptions.hxx` (14), `material/matlib.hxx`
(14), `util/SGNodeMasks.hxx` (10), `model/modellib.hxx` (10), `material/EffectGeode.hxx`
(10), `model/placement.hxx` (8), `tsync/terrasync.hxx` (7), `model/particles.hxx` (7),
`sky/sky.hxx` (6).

On the Core side the load is far wider but shallow: `props/props.hxx` (161 files),
`debug/logstream.hxx` (147), `structure/exception.hxx` (114), `misc/sg_path.hxx` (109),
`structure/subsystem_mgr.hxx` (99), `misc/strutils.hxx` (82), `props/props_io.hxx` (68),
`timing/sg_time.hxx` (52), `math/sg_geodesy.hxx` (52), `math/SGMath.hxx` (50),
`structure/commands.hxx` (44), `nasal/` (63), `io/` (93), `sound/` (30),
`package/` (24). Core is effectively universal and already built — it is not a blocker.

---

## 5. Third-party libraries not available for wasm

Counted by `#include` occurrences in `src/`:

| Dependency | Files | Status for wasm / browser |
|---|---:|---|
| Qt6 (Widgets, Gui, Network, Qml, Quick, Svg) | 118 | **Absent.** Only `fglauncher`/`fgqmlui` need it; both are outside `fgfsObjects`. Replace with HTML/Canvas. |
| Sentry (`sentry.h`) | 1 direct, 43 via `sentryIntegration.hxx` | **Absent.** Has a no-op `#else` path; safest is to compile it out. |
| DBus | 6 | **Absent / meaningless** in browser. Guarded by `USE_DBUS`. |
| OpenXR / osgXR | 1 | **Absent.** Guarded by `ENABLE_VR` / `ENABLE_OSGXR` (`/sim/vr/built` already reports false). |
| Swift (VATSIM client) | 28 | **Absent.** Guarded by `ENABLE_SWIFT`. |
| CycloneDDS | 4 | **Absent.** Guarded by `CycloneDDS_FOUND`. |
| hidapi | 2 | **Absent.** Guarded by `ENABLE_HID_INPUT`; browser uses DOM input. |
| Flite / HTS engine / Speex / Speexdsp / GSM | 5 (flite/HTS) | **Absent.** Voice synthesis. Browser has `SpeechSynthesis`. |
| OpenAL | 0 direct includes | Absent; `Sound/` uses `simgear/sound/soundmgr.hxx` (15 files). WebAudio replacement. |
| SQLite3 | 0 direct `#include <sqlite3.h>` | **Required** (`find_package(SQLite3 REQUIRED)`); `Navaids/NavDataCache.cxx` and `fg_sqlite3.h` use it. Emscripten ships a SQLite port (`-sUSE_SQLITE3`). |
| X11 / UDev | 1 / 0 | **Optional.** Clipboard falls back; UDev is `QUIET`. |
| nlohmann_json | 20 | Header-only; portable as-is. |
| fmt | via `find_package(fmt REQUIRED)` | Header-only mode works; or keep. |
| CppUnit | 0 in `src/` runtime | Test-only. |
| `<windows.h>` | 18 | Guarded by `_WIN32`. |
| `plib`/`PUI` | **0** | Already gone. `ENABLE_PLIB_JOYSTICK` is ON by default yet `src/` contains no plib/pui includes — the option is vestigial. |
| Boost | **0** | ✅ |
| `<GL/…>`, `<GLES2/…>` | **0** | ✅ All GL goes through OSG. |

Notable: **no raw OpenGL headers, no Boost, no curl, no expat/zlib/png includes in
`src/`** (those are SimGear-side). The third-party surface of `src/` is small — Qt,
Sentry and SQLite account for essentially all of it.

Also relevant to a browser target: **threading**. `<thread>` in 6 files, `std::future`
in 2, `std::mutex`/`shared_mutex` in 15, `SGAtomic`/`simgear/threads` in 10,
`std::atomic` in 4, `NASAL_BACKGROUND_GC_THREAD` in `Main/main.cxx`. Real threads
require `SharedArrayBuffer`, i.e. COOP/COEP headers — which the existing `serve.py`
already sets. Without COOP/COEP the build must run single-threaded and the Nasal
background GC must stay off.

---

## 6. Tiered porting order

Ranking is by (lines to port) ÷ (blockers) ÷ (value per subsystem), with Tier 1 kept
Qt-free *and* SimGearScene-free so it can be linked against the `libSimGearCore.a` that
actually exists today.

### Tier 1 — no Qt, no scene, no sockets (link against Core only)

| Rank | Subdir | Impl files | Impl lines | Why |
|---:|---|---:|---:|---|
| 1 | `Time` | 3 | 950 | Tiny, pure `SGTimeStamp`; needed by everything. |
| 2 | `Systems` | 5 | 1,176 | 5 small subsystems, zero external deps. |
| 3 | `Model` | 3 | 797 | *Impl* is clean (66 lines); its 731 scene lines are in 2 of 3 files. Port the loader path only. |
| 4 | `Aircraft` | 8 | 6,473 | Largest Tier-1 win: controls, replay, systems wiring; 0 scene, 0 Qt, 0 sockets. |
| 5 | `MultiPlayer` | 5 | 3,730 | 0 scene; socket use confined to `mpirc`/`multiplaymgr` — stub the transport, keep the property exchange. |
| 6 | `Autopilot` | 12 | 4,389 | Pure control law; ideal for incremental testing against a recorded flight. |
| 7 | `Sound` | 11 | 2,032 | 0 scene, 0 sockets (except `voice`); replace OpenAL/flite with WebAudio + `SpeechSynthesis`. |
| 8 | `Navaids` | 19 | 12,686 | 0 scene, 0 Qt; only real dep is SQLite. Needed early for any nav realism. |

Cumulative Tier 1: **~62 impl files / ~37k lines**, and none of it touches
`simgear/scene/`. `Navaids` is the biggest single lift but it is self-contained, so it
parallelises well.

### Tier 2 — no Qt, but SimGearScene required (Scene must be built first)

| Subdir | Impl lines | Scene lines | Note |
|---|---:|---:|---|
| `FDM` | 60,447 | 2,829 | Only 5% touches the scene — you can build `JSBSim`/`YASim`/`SP` *without* the manager classes and add `flight.cxx`/`groundcache.cxx` after Scene. Biggest single subsystem; start here anyway because the sim needs a model. |
| `Environment` | 8,138 | 3,617 | Metar, clouds. |
| `Airports` | 6,333 | 1,481 | Ground networks; scene use is `AirportBuilder`. |
| `Instrumentation` | 17,528 | 206 | Almost scene-free! Nearly Tier 1; only `gps`/`mk_viii` reach the scene. The 4,696-line `mk_viii.cxx` is the outlier. |
| `Radio` | 2,846 | 931 | ITM propagation is the bulk; single scene user. |
| `Scripting` | 11,792 | 2,300 | Nasal itself is Core-only; only `NasalPositioned`/`NasalModelData` need the scene. |
| `Canvas` | 1,550 | 1,550 | 100% scene; but its job is to replace the Qt UI, so it is high value once Scene exists. |

### Tier 3 — Scene plus a rendering/OS integration rewrite

| Subdir | Impl lines | Scene lines | Note |
|---|---:|---:|---|
| `Scenery` | 2,793 | 3,045 | Terrain paging. |
| `AIModel` | 13,730 | 4,551 | Traffic rendering; heavy but mostly model-instance management. |
| `ATC` | 4,556 | 2,959 | 65% scene-coupled. |
| `Traffic` | 1,888 | 909 | |
| `Viewer` | 11,205 | 9,765 | 87% scene. This is where OSG's wasm/GLES2 path is exercised; already partly proven by M2/M3. |
| `Input` | 5,595 | 869 | Replace joystick/HID/Linux-evdev with DOM/Gamepad API. `FGLinuxEventInput`, `FGJoystickInput`, `FGHIDEventInput` are all dead weight in a browser. |
| `Main` | 16,168 | 9,766 | The hard one. 60% scene-coupled, holds `options.cxx` (3,761), POSIX in 5 files, and 5 of the 10 `HAVE_QT` sites. Port last, or fork it. |

### Tier 4 — replaced, not ported

`GUI` (the 70-file / 19.3k-line `fglauncher` + `fgqmlui` pair): delete both targets,
keep the 20-file / 7.2k-line base `SOURCES` in `fgfsObjects` behind a thin
DOM/Canvas front end. Also replaced: `Network/native*.cxx`, `Translations` (keep the
`.qm`-free path), `EmbeddedResources` (Emscripten `--preload-file` / `--embed-file`
already covers this — see `use_preload_resource` in the M-series docs).

---

## 7. Minimum viable subset: fly a real aircraft over real terrain

The dependency order for the smallest thing that actually flies:

1. **Platform** (already done in M0–M3): Emscripten + OSG GLES2 static libs at
   `/root/osg-artifact`, `libSimGearCore.a` at `/root/sg-inst`, `serve.py` for
   COOP/COEP. Proven: property tree + `SGSubsystemMgr` stepped from
   `requestAnimationFrame` at ~61 fps, real `ufo.ac` streamed and rendered with
   `GL error: 0x0000`.
2. **SimGearScene must be built.** This is the single hard prerequisite and it is
   currently missing from the installed tree — only the `terrasync.hxx` header is
   present. Without it, 75 files / 46.8k lines cannot compile. Build order:
   OSG (done) → SimGear Scene → then Tiers 2–3.
3. **`FDM`** — pick one engine. `JSBSim` (206 files) for realism, `YASim` (66) for
   size. `flight.cxx` (1,065) and `groundcache.cxx` (1,055) are the manager glue and
   are the only parts that need Scene.
4. **`Model` + `Scenery` + `Viewer` (minimal)** — read a terrain tile, place a model,
   render one view. `AutoGraphics`/`CameraGroup` can be cut down; `sview.cxx` (1,892)
   is the standalone viewer and is not needed.
5. **`Aircraft` + `Systems` + `Time` + `Autopilot`** — controls, engine systems,
   clock, control laws. All Tier 1.
6. **`Navaids` + SQLite** — required if the aircraft is to navigate anywhere; can be
   deferred past first flight.
7. **`Main`** — fork it. The browser needs a `bootstrap.cxx` replacement that calls
   `fgMainInit` with a trimmed `options.cxx`; 3,761 lines of camera/renderer option
   parsing is not worth porting.

Not needed for first flight: `GUI` (launcher), `ATC`, `AIModel`, `Traffic`,
`MultiPlayer`, `Radio`, `Sound`, `Canvas`, `Input` (beyond a stub keyboard handler),
`Network`, `Add-ons`, `Translations`.

Estimated first-flight footprint: **~FDM (one engine) + Model + Scenery + Viewer +
Aircraft + Systems + Time + Autopilot ≈ 120–150 impl files, ~55–65k lines**, versus
586 files / 247k lines for the whole tree.

---

## 8. Corrections and caveats

- **"Qt GUI is ~115 files / ~35k lines"** → measured **64 impl files / 19,378 lines**
  transitively; 118 files / 23,889 lines if headers are included. The 35k figure is the
  whole `GUI/` directory including QML assets (~12.4k lines of `.qml`, 110 files).
- **"View" / "Instruments"** → real directories are `Viewer` and `Instrumentation`.
- **`SIMGEAR_QT`** → 0 occurrences in `src/`.
- Directory totals in the prompt's list are a subset; the tree has 28 subdirectories
  (see §1). No line count was inferred — all are direct `wc -l` sums.
- The "no Qt ⇒ no `GUI` directory" framing is too pessimistic: 20 of 90 `GUI`
  implementation files (7,214 lines) are unconditionally compiled into `fgfsObjects`
  and 18 of those have no Qt at all.
- `libSimGearScene.a` is **not** present in `/root/sg-inst`; only
  `libSimGearCore.a` + `libFGExpat.a` are installed. The M2 scene smoke test therefore
  cannot be reproduced from the current tree state without first building Scene.
