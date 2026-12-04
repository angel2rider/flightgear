# HANDOFF — FlightGear in the browser (WebAssembly / WebGL2)

Written for whoever picks this up next. It states what is actually proven, how to
verify it in minutes, every workaround and why it exists, and what to do next.
Read `README.md` for the running log; read this first for orientation.

---

## 1. The goal, stated honestly

The ask was: *FlightGear fully playable in a browser, at native speed, with all
official features.*

Nothing here proves that is impossible — but nothing here is close to it either.
What has been established is the part that could have killed the project:

> FlightGear's exact dependency stack — **Emscripten → flightgear/openscenegraph
> (GLES2) → SimGear** — cross-compiles to wasm, links, streams real fgdata assets
> over HTTP, parses a real aircraft through SimGear's own reader, renders it with
> textures at **zero GL errors**, and steps SimGear's property tree and subsystem
> manager from `requestAnimationFrame` at ~61 fps.

**Not started:** FlightGear's own 900 source files. `src/` has never been
compiled for wasm. That is where the remaining years of work are.

Be precise when reporting status to anyone: *the platform is proven; the
application is not ported.*

---

## 2. Where everything lives

| What | Where |
|---|---|
| Working fork | `github.com/angel2rider/flightgear`, branch **`next`** (also `wasm-m0`) |
| CI | `.github/workflows/wasm-m0.yml` (9 jobs) |
| Port scaffolding | `wasm/` in that fork |
| Upstreams patched | `gitlab.com/flightgear/openscenegraph` @ `next`, `gitlab.com/flightgear/simgear` @ `next` |
| Content source | `gitlab.com/flightgear/fgdata` — aircraft models now live in **per-aircraft repos**, only `ufo`/`Generic`/`Instruments` remain in fgdata |

Local trees on the machine this was built on (safe to delete, all reproducible
from CI):

```
/root/fg-fork         the GitHub fork checkout
/root/flightgear      the GitLab flightgear checkout (port docs live in wasm/)
/root/osg-fork        openscenegraph fork, patched
/root/simgear         simgear, patched
/root/simgear-src     (created by CI steps locally when reproducing)
/root/wasm-build      OSG build tree + osg-install, deps-install
/root/fgdata-sparse   sparse fgdata (Aircraft/ufo only, ~2 MB)
```

**Housekeeping:** a stray fork `abhinavthewc-quick/flightgear` still exists from
a mis-targeted `gh repo fork`. The current token cannot delete it. From that
account: `gh auth refresh -s delete_repo && gh repo delete abhinavthewc-quick/flightgear --confirm`.

---

## 3. Verify it yourself

CI does all heavy compilation. Locally you only need `node`, `python3`,
`google-chrome` and optionally `emsdk`.

```sh
cd /root/fg-fork
gh run list --limit 3           # expect: deps/osg/simgear-headless/smoke/m1-core/
                                #         simgear-scene/m2-scene/m3-model = ✓
                                #         simgear (exploratory)        = ✗ by design
```

End-to-end artefacts (screenshots, page logs) are uploaded per job:

```sh
gh run download <run-id> -n m3-model -D /tmp/m3
cat /tmp/m3/m3/page-log.txt      # the module's own output
open /tmp/m3/m3/screenshot.png   # what actually rendered
```

Expected M3 output — if you see this, the whole stack is alive:

```
asset ufo.ac (861109 B, network)
M3 GL_VERSION: OpenGL ES 3.0 (WebGL 2.0 (OpenGL ES 3.0 Chromium))
M3 model loaded: 10 drawables, 25692 vertices
M3 bounding radius: 9.72
M3 MESH OK
M3 OK: real model in the render loop
M3 GL_VIEWPORT: 0 0 800 600, GL error: 0x0000
```

Local reproduction (needs emsdk activated first: `source ~/emsdk/emsdk_env.sh`):

```sh
wasm/build-deps.sh /root/wasm-build /root/osg-fork /root/simgear
cd /root/fg-fork && wasm/smoke/run.sh /root/wasm-build      # M0 cube
```

Serve **any** build with `wasm/serve.py <port> <dir>` — never plain
`python3 -m http.server`. See §6, trap 1.

---

## 4. Code map

| File | What it proves |
|---|---|
| `wasm/build-deps.sh` | Reproducible wasm cross-build of OSG (GLES2) + SimGear. Usage: `<buildroot> [<osg-src>] [<simgear-src>]` |
| `wasm/serve.py` | Static server sending COOP/COEP. Required for `SharedArrayBuffer`/pthreads. Usage: `<port> <dir>` |
| `wasm/smoke/smoke.cxx` | M0: OSG renders a cube using **six element buffers** (regression test for the EBO bug) |
| `wasm/m1/core.cxx` | M1: `SGPropertyNode` + `SGSubsystemMgr` stepped from `requestAnimationFrame`; integrator climbs 1000 ft at 20 ft/s |
| `wasm/m2/scene.cxx` | M2: `libSimGearScene.a` links and `SGSceneFeatures` initialises alongside the renderer |
| `wasm/m3/model.cxx` | M3: real `ufo.ac` loaded via SimGear's `ReaderWriterAC3D`, textured, rendered |
| `wasm/smoke/capture.mjs` | Playwright harness: loads the page, collects console + the page's log panel, asserts a marker, writes `screenshot.png` / `result.json` / `page-log.txt`. Env: `SMOKE_URL`, `SMOKE_OUT`, `SMOKE_MARKER`, `SMOKE_WAIT_MS`, `SMOKE_SETTLE_MS` |
| `wasm/shim/getrandom.c` | Emscripten has `getentropy` but **no `getrandom`** |
| `wasm/shim/pthread_setname_np.c` | Not provided by Emscripten; thread names are meaningless in a browser |
| `wasm/shim/gl_gles3_compat.h` | GLES3/WebGL2 enums missing from Emscripten's GLES2 headers. Force-included (`-include`) |
| `wasm/m3/index.html` | Asset streaming + Cache API + **the GL call tracer** (`?glcheck=1`) |

The tracer is the single most useful diagnostic in the repo. It wraps every
WebGL entry point and logs the first call that errors, with arguments:

```
GL ERROR 0x500 after texParameterf(3553, 34049, 0)
```

That one line identified the LOD-bias bug in minutes instead of days. Reuse it.

---

## 5. Patches — what each one is for

CI applies these to the upstream checkouts before configuring:

| Patch | Applies to | Why |
|---|---|---|
| `osg-ptr-fun.patch` | OSG fork | `std::ptr_fun`/`std::not1` removed in C++17; the fork already replaced `std::mem_fun_ref` but not this one |
| `osg-ebo-bind.patch` | OSG fork | **Real upstream bug.** `VertexArrayState::bindElementBufferObject` compiled a dirty EBO without binding it first, so with several EBOs per `Geometry` uploads landed in the wrong buffer → `GL_INVALID_VALUE`. Blocks every indexed mesh |
| `osg-webgl-lod-bias.patch` | OSG fork | WebGL *advertises* `EXT_texture_lod_bias` then rejects `glTexParameterf` → `GL_INVALID_ENUM`. Skipped under GLES |
| `simgear-browser-port.patch` | SimGear | `find_package(Pango REQUIRED)` is unconditional although only `canvas/` uses it; `canvas/` is traversed even when the scene target does not exist; the same for its tests and the `Pango::Pango` link |
| `osg-cxx17-compat.patch` | **not applied** | Kept only as the fix for the *upstream* OSG 3.6.5 tarball. The fork already contains the `mem_fun_ref` half, so applying it to the fork fails. Do not "fix" this by applying both |

All three OSG patches are legitimate upstream contributions. Filing them
(especially the element-buffer one) is worth doing and costs an afternoon.

---

## 6. Traps — each of these cost real time

1. **`SharedArrayBuffer` needs cross-origin isolation.** SimGear's log stream is
   an `SGThread`; the first `SG_LOG` constructs a `std::thread`. Without
   `-pthread` the module aborts with `thread constructor failed`. With
   `-pthread`, every page must be served with
   `Cross-Origin-Opener-Policy: same-origin` and
   `Cross-Origin-Embedder-Policy: require-corp`. `wasm/serve.py` does this.
2. **`-pthread` must match everywhere.** wasm-ld refuses to mix threaded and
   non-threaded objects (`--shared-memory is disallowed …`). If you change one
   library's flags you must change all of them *and* bust the cache key.
3. **Emscripten sets `CMAKE_FIND_ROOT_PATH_MODE_*` to `ONLY`.** Anything outside
   the sysroot is invisible to `find_package`. Pass `BOTH` — this, not hint
   paths, was why OSG "was not found".
4. **No CMake package config from OSG.** Drive `find_package(OpenSceneGraph)`
   with `CMAKE_PREFIX_PATH` + `CMAKE_LIBRARY_PATH` + `CMAKE_INCLUDE_PATH`.
   Plugins live in `lib/osgPlugins-3.6.5/`, **not** `lib/` — link with an extra `-L`.
5. **SimGear's install tree omits the scene headers.** `ReaderWriterAC3D.hxx` is
   not installed; clone the source and add it to the include path.
6. **Bare `.c` files on the `em++` link line do not resolve symbols.** Compile
   shims with `emcc -c` first and link the `.o`. This looks like a link-order bug
   and is not one.
7. **Static archive ordering still matters.** Shims/`.o` must come *after*
   `libSimGearCore.a`.
8. **`ENABLE_SOUND=OFF` does not gate SimGear's sound sources.** `USE_AEONWAVE`
   defaults ON and AeonWave has no wasm build. Use `-DUSE_AEONWAVE=OFF`
   (Emscripten ships OpenAL) and add `sysroot/include/AL` to the include path,
   because SimGear includes `<al.h>`, not `<AL/al.h>`.
9. **Embedded windows start 0×0** → aspect `0/0` → NaN projection → geometry is
   submitted but never appears. Set `setViewport()` and
   `setProjectionMatrixAsPerspective()` explicitly.
10. **`-sMODULARIZE` + `-sEXPORT_NAME` cannot use Emscripten's generated HTML
    shell.** Emit `.js` and write your own page.
11. **Load order:** the `model.js` factory must be parsed before any inline
    script that calls it; and do not name a function `boot` if an element has
    `id="boot"` (named-element globals collide).
12. **A `--preload-file` build hides missing asset code paths.** It bundles the
    files into the module, so HTTP fetch bugs only appear once you switch.

---

## 7. Decisions taken, and what was rejected

| Decision | Why | Rejected alternative |
|---|---|---|
| **WebGL2/GLES2, not WebGPU** | OSG has no WebGPU backend and nobody is writing one. WebGPU is reachable only via Emscripten's experimental GLES-on-WebGPU translation (`-sUSE_WEBGPU=1`, Emscripten ≥5.0) — a translation, not parity | Native WebGPU renderer (would mean writing a renderer, not porting one); osgVerse (a different engine with its own maintenance burden) |
| **Drop Canvas 2D (`SIMGEAR_WITH_CANVAS=OFF`)** | Pango/glib/harfbuzz have no wasm build; nothing outside `simgear/canvas` uses canvas | Cross-build the whole Pango chain (weeks, no payoff yet) |
| **Stream assets over HTTP + Cache API** | fgdata is gigabytes; preloading cannot work | `--preload-file` (fine only for the 2 MB smoke test) |
| **Patch upstream rather than fork-and-diverge** | The three OSG fixes are small, isolated and upstreamable | Carrying a private copy of OSG's renderer |
| **All heavy builds in GitHub Actions** | The host has a CPU quota; a local OSG build risks the box being suspended | Local builds only |

---

## 8. What is proven vs. what is next

**Proven (with CI green):** wasm toolchain; OSG GLES2 build + plugin set;
SimGear core and scene libraries; indexed rendering; property tree + subsystem
stepping; HTTP asset streaming with caching; a real fgdata aircraft rendering
textured with zero GL errors.

**Next, in the order I would take them:**

1. **Terrain.** SimGear's quad-tree + tile loading under wasm, plus a tile-pack
   fetcher reusing the M3 streaming code. This is the last *platform* foundation.
2. **Compile `src/`.** Add a CI job that configures FlightGear itself for wasm and
   reports the blocker list. Expect it to fail loudly; the value is the inventory
   (Qt, sockets, Sentry, TerraSync downloader).
3. **Qt removal.** 115 files / ~35k lines: the launcher and in-sim dialogs. Plan
   an HTML shell and drive the property tree from JS over a small binding layer.
4. **Networking.** Browsers have no raw sockets. MultiPlayer needs a WebSocket
   relay; VATSIM/swift/FGCom need server-side proxies. Anything requiring a
   socket has to be re-architected, not ported.
5. **Performance and threads.** `SharedArrayBuffer` works, so worker threads are
   available — but every page then needs COOP/COEP, which constrains hosting.

---

## 9. Milestone naming — the plan drifted from reality

The original plan in `artifacts/` used M0–M6 for feature milestones. What was
actually built reused those labels for **foundations**:

| Label | Plan meant | What it actually is now |
|---|---|---|
| M0 | toolchain proof | OSG renders indexed geometry in WebGL2 — **passed** |
| M1 | headless flight core | property tree + subsystem manager stepping — **passed** |
| M2 | terrain + aircraft | (a) SimGear *scene library* links — **passed**; terrain is **not** done |
| M3 | input/controls/audio | real fgdata aircraft rendered from HTTP-streamed assets — **passed**; input/audio are **not** done |
| M4 | terrain + aircraft catalogue + launcher | real BTG terrain tile parsed by SimGearCore `SGBinObject` and rendered as an OSG mesh (EGKL, v7, 490 verts / 2841 indices); FGAddon catalogue generator (673 unique ids from 674 packages -- FGAddon declares id `p2v` twice) + apt.dat airports generator (34,074 airports) + HTML launcher replacing fglauncher/fgqmlui are built and committed. Proof status: see the "M4 gate honesty" note below — an `M4 OK` line is **not** proof of pixels |

If you write status docs, keep the right-hand column's meaning; the left is
historical. Do not assume "M3 done" means input and audio exist.

### M4 gate honesty (read before trusting a green run)

`M4 OK` is printed from `main()` before the main loop starts; it proves the
scene graph was *built*, nothing more. `M4 RENDER OK` is now printed from a
`Camera::setFinalDrawCallback` that runs inside the render stage, before
`swapBuffers()`, after a `glReadPixels` sampled the framebuffer. Two traps are
recorded here because both produced false greens:

- **Never gate on `glGetError()`.** The `?glcheck=1` JS tracer calls
  `glGetError()` after every GL entry point to attribute errors to a call name,
  which consumes the error flag. A later `glGetError()` therefore reads
  `0x0000` even while the log is full of `INVALID_OPERATION`.
- **Never read pixels after `frame()` returns.** WebGL leaves the drawing buffer
  undefined once it is presented, so a post-swap read can see only the clear
  colour and report a blank scene that in fact rendered. Read in the final draw
  callback, where the buffer is still owned by us.

The current gate prints `M4 RENDER PIXELS nonbg=<n> sampled=<n>` and withholds
`M4 RENDER OK` when `nonbg == 0`. Cross-check a green run by decoding
`screenshot.png` and confirming the canvas region is not uniformly `(13,18,26)`.

### The launcher selftest gate

The pixel gate says nothing about the launcher's argv contract. `launcher.js`
carries a pure, DOM-free `runSelftest()` that `?selftest=1` runs and prints as
`LAUNCHER SELFTEST OK` (or `LAUNCHER SELFTEST FAILED: N failure(s)`), and the
`M4 parse a real BTG terrain tile -> osg mesh` job now browses that URL as its
own step, after the render proof, with `SMOKE_MARKER: 'LAUNCHER SELFTEST OK'`
and a `grep -q` backstop on `m4/selftest/page-log.txt`. Without it a
`buildArgs`/`filterAircraft`/`sortAircraft` regression would still have shown
`M4 RENDER OK`, because the render proof only cares about pixels.

Note `capture.mjs` marks success from whatever `SMOKE_MARKER` names; it used to
hard-code `'M0 OK'`, which made the console fast path dead for every other
milestone. If a new gate hangs to timeout, check that first.

To run it locally without a browser:

    node -e 'const L=require("./wasm/m4/launcher.js"); const r=L.runSelftest();
             console.log(r.lines.map(l=>l.text).join("\n")); process.exit(r.ok?0:1);'

---

## 10. Ideas that may save you time

- **Feed SimGear's scene tree to OSG, not the reverse.** SimGear already builds
  `osg::Group`s; a browser renderer only needs an OSG `GraphicsWindow` backed by
  WebGL2. That is exactly what the harnesses do — keep that boundary.
- **Use the GL tracer first, always.** Any "invalid enumerant/value" is a
  five-minute job with it and a multi-day slog without it.
- **Bisect OSG features by primitive set.** The EBO bug appeared only with
  multiple element buffers; one buffer never failed. When something renders
  wrongly, reduce to one drawable with one primitive set first.
- **`EM_ASM`/`EM_JS` shims beat porting libc.** `getrandom` and
  `pthread_setname_np` took minutes each and need no maintenance.
- **Cache cold builds are ~11 minutes; warm are ~1.** Everything heavy is keyed
  on `emsdk / branch / patch` versions — bump the key whenever you touch flags,
  and do not assume a "passing" cache is testing your new code.

---

## 11. One-paragraph summary for a third party

FlightGear's rendering and simulation stack has been ported to WebAssembly and
runs in a browser: Emscripten builds FlightGear's OpenSceneGraph fork with the
GLES2 profile, SimGear's core and scene libraries cross-compile, OSG renders
indexed meshes over a WebGL2 context with no GL errors, SimGear's property tree
and subsystem manager step at ~61 fps driven from `requestAnimationFrame`, and a
real `ufo.ac` aircraft model from fgdata is fetched over HTTP, cached in the
Cache API, parsed by SimGear's AC3D reader and drawn with its textures. Three
genuine bugs in that stack were found and fixed, including an element-buffer
binding bug in OpenSceneGraph that broke every indexed mesh. FlightGear's own
application code — including a Qt-based GUI and a socket-based networking
layer — has not been ported; that is the bulk of the remaining work, and it is
conventional engineering rather than unresolved risk.
