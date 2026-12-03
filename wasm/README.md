# Browser / WebAssembly port

Scaffolding for building FlightGear for the web (WebAssembly + WebGL2/GLES2;
WebGPU only via Emscripten's GLES translation layer).

> **Picking this up? Read [`HANDOFF.md`](HANDOFF.md) first** — it has the status,
> the verification commands, every workaround with its reason, and the traps.
> This file is the chronological log of what each milestone proved.

**Status: M0–M3 foundations passed, all verified on CI.** FlightGear's own
`src/` is **not** compiled yet — that is the remaining work.

The M0 goal was narrow and deliberate:

> Prove that the exact dependency stack FlightGear needs — Emscripten →
> OpenSceneGraph (GLES2 profile) → SimGear — cross-compiles to wasm and renders a
> scene-graph frame in a browser.

Until that is green, no amount of FlightGear source editing is testable.

## Why the order is forced

`src/` cannot link on its own:

- **670 of 900** C++ files include `simgear/` headers, so SimGear must build first.
- SimGear depends on OpenSceneGraph — but **not upstream OSG**. `simgear/CMakeLists.txt`
  hard-fails with "Upstream version of OpenSceneGraph found, but a forked version for
  FlightGear is required" unless `OPENSCENEGRAPH_FG_MAJOR_VERSION` exists and matches
  SimGear's version exactly.
- Therefore the chain is
  **Emscripten → flightgear/openscenegraph (fork) → SimGear → flightgear**.

## Known constraint: WebGPU

OpenSceneGraph has no WebGPU backend and no-one upstream is writing one. The only
browser path that works today is:

    OSG GLES2 profile  ->  Emscripten GLES2 shim  ->  WebGL2 context in the browser

WebGPU is reachable *only* through Emscripten's experimental GLES-on-WebGPU
translation layer (`-sUSE_WEBGPU=1`, Emscripten >= 5.0). It is a translation, not a
native WebGPU renderer, and it is not a parity path. Plan for WebGL2 as the baseline.

## Required OSG configuration

The upstream reference is `osg/examples/osgemscripten/`. The non-obvious flags are:

| Flag | Value | Why |
|------|-------|-----|
| `OPENGL_PROFILE` | `GLES2` | Emscripten exposes WebGL as GLES2/GLES3; GLES3 drags in EGL windowing |
| `OSG_WINDOWING_SYSTEM` | `None` | No native windowing in a browser |
| `EGL_LIBRARY` | `GL` | Suppresses an unsatisfiable EGL link that GLES3/EGL detection adds |
| `OSG_GL1/GL2/GLES1_AVAILABLE` | `OFF` | Not present under wasm |
| `DYNAMIC_OPENTHREADS` / `DYNAMIC_OPENSCENEGRAPH` | `OFF` | Emscripten static linking only |
| `_OPENTHREADS_ATOMIC_USE_GCC_BUILTINS_EXITCODE` | `0` | Stops OpenThreads' configure-time probe failing |

## M0 result (measured) — PASSED

Verified twice, in independent environments:

| | Local | CI |
|---|---|---|
| Emscripten | 7.0.1 | 3.1.74 |
| Browser | Chrome headless (SwiftShader) | Playwright Chromium (ANGLE/Vulkan/SwiftShader) |
| OSG source | upstream 3.6.5 | **flightgear/openscenegraph fork (`next`)** |
| Result | 18.66% of canvas is geometry, 1260 colours | 18.63%, 1277 colours |

Reports from the module:

    M0 GL_VERSION: OpenGL ES 3.0 (WebGL 2.0 (OpenGL ES 3.0 Chromium))
    M0 GL_VENDOR:  WebKit
    M0 OK: scene graph built, entering render loop
    M0 GL_VIEWPORT after frame: 0 0 800 600
    M0 GL error: 0x0000

Evidence: `artifacts/reports/m0/m0-render.png` (local),
`artifacts/reports/m0/m0-render-ci.png` (CI), and the CI screenshot +
`result.json` captured by `wasm/smoke/capture.mjs`.

The wasm module is ~2.0 MB and builds with a single `em++` link.

CI workflow: https://github.com/angel2rider/flightgear/actions/workflows/wasm-m0.yml

## M1 result (measured) — PASSED

`wasm/m1/core.cxx` links `libSimGearCore.a` into a wasm module and drives
`SGSubsystemMgr` from `requestAnimationFrame`. Headless Chromium output:

    M1 property tree: root child count = 1
    M1 property tree: /sim/aircraft = c172p
    M1 property tree: /sim/aircraft-database/version = 7
    M1 subsystem mgr: lookup of 'integrator' succeeded
    M1 OK: entering frame loop
    M1 property tree: /sim/position/altitude-ft = 1020.187
    M1 subsystem mgr: 62 updates, sim time 1.009 s
    M1 listener fired 62 times, last 1020.187
    M1 frames: 62 over 1.01 s wall

The integrator starts at 1000 ft with 20 ft/s vertical speed; after 1.009 s of
simulated time it reads 1020.187 ft, exactly 20.18 ft of climb. Property
listeners fire once per update. The simulated world steps correctly in a
browser at ~61 fps.

**This means flight dynamics and systems code has somewhere to live.**

## SimGear headless: what it took

| Step | Change |
|---|---|
| `LibLZMA` | no Emscripten port — cross-built xz 5.4.6 |
| `CURL` | hard `REQUIRED`, wrong transport for a browser — cross-built a minimal static libcurl |
| `c-ares` | required >= 1.17 — cross-built; its CLI tools need `getrandom`, which Emscripten lacks |
| `Pango` | only used by canvas — made conditional on non-headless |
| canvas dir | traversed even in headless, pulling in scene-only targets — skipped when headless |
| expat entropy | bundled expat aborts without an entropy source — define `HAVE_GETENTROPY` |
| `strerror_r` | `_GNU_SOURCE` is defined but returns `int` (musl-style) — select by overload |
| **threads** | **log stream is an `SGThread`; the first `SG_LOG` constructs a `std::thread`. Without `-pthread` the module aborts.** The library must be built with `-pthread`, and pages must be served with **COOP/COEP** so `SharedArrayBuffer` exists |

## M2 foundation result (measured) — PASSED

`libSimGearScene.a` (7.6 MB) and `libSimGearCore.a` (25 MB) both cross-compile
to wasm. `wasm/m2/scene.cxx` links them into a renderer and initialises
`SGSceneFeatures`:

    M2 SimGear scene: features initialised (max texture size 4096, VPB off)
    M0 GL_VERSION: OpenGL ES 3.0 (WebGL 2.0 (OpenGL ES 3.0 Chromium))
    M2 OK: OSG + SimGear scene linked, entering render loop
    M2 GL error: 0x0000

The indexed cube still renders (19.2% of the canvas, 1278 distinct colours), so
the graphics stack and SimGear's scene library coexist in one module.

### The browser profile

Pango is used only by `simgear/canvas`, and nothing outside it references canvas,
so the port builds a profile that keeps the graphics stack (terrain, models,
effects, sound via OpenAL) and drops the Canvas 2D UI layer for HTML to replace.

    -DSIMGEAR_HEADLESS=OFF      # keep the graphics stack
    -DSIMGEAR_WITH_CANVAS=OFF   # no Pango / glib / harfbuzz
    -DUSE_AEONWAVE=OFF          # Emscripten ships OpenAL

### Element-buffer bug (fixed, worth upstreaming)

`osg::VertexArrayState::bindElementBufferObject` compiled a dirty element buffer
without binding it first, while `compileBuffer()` uploads through `glBufferData`
on whatever buffer happens to be bound. With several element buffers per
`Geometry` — every real model and terrain tile — each upload landed in the wrong
buffer and later primitive sets drew out of range (`GL_INVALID_VALUE`). Fixed in
`wasm/patches/osg-ebo-bind.patch`; the M0 harness now uses six element buffers
and reports `GL error: 0x0000`.

## M3 result (measured) — PASSED

A genuine FlightGear asset, `Aircraft/ufo/Models/ufo.ac` from fgdata, is fetched
over HTTP, parsed by SimGear's `ReaderWriterAC3D`, and rendered with its textures:

    asset cursor.rgb (2117 B, network)
    asset grid.png (127 B, network)
    asset sign.rgb (8637 B, network)
    asset ufo.ac (861109 B, network)
    M3 GL_VERSION: OpenGL ES 3.0 (WebGL 2.0 (OpenGL ES 3.0 Chromium))
    M3 model loaded: 10 drawables, 25692 vertices
    M3 bounding radius: 9.72
    M3 MESH OK
    M3 OK: real model in the render loop
    M3 GL_VIEWPORT: 0 0 800 600, GL error: 0x0000

Zero GL errors with the tracer active. Evidence:
`artifacts/reports/m0/m3-aircraft.png`.

### Asset delivery (this is the M4 pattern)

`--preload-file` does not scale to fgdata's gigabytes, so the page:

1. instantiates the module with `-sMODULARIZE -sINVOKE_RUN=0`,
2. fetches `assets.json`, then each file over HTTP,
3. writes them into the Emscripten filesystem,
4. caches them in the **Cache API** so a revisit is instant,
5. only then calls `main()`.

### Two more upstream bugs found

| Bug | Detail |
|---|---|
| **`GL_TEXTURE_LOD_BIAS`** | WebGL advertises `EXT_texture_lod_bias` in `GL_EXTENSIONS`, so OSG's capability check passes, but `glTexParameterf` then raises `GL_INVALID_ENUM`. Found with the in-page GL tracer (below). Skipped on GLES targets — see `wasm/patches/osg-webgl-lod-bias.patch` |
| **Missing PNG plugin** | `find_package(PNG)` cannot see Emscripten's port libraries, so `osgdb_png` was silently never built and no texture could load. Point CMake at the sysroot explicitly |

### The GL call tracer

`wasm/m3/index.html?glcheck=1` wraps every WebGL entry point and logs the first
call that raises an error, with its arguments:

    GL ERROR 0x500 after texParameterf(3553, 34049, 0)

That identified the LOD-bias call immediately. Keep it: it is the tool that turns
"invalid enumerant" warnings into a concrete fix.

## Additional environment findings

1. **`std::mem_fun_ref` / `std::ptr_fun` / `std::not1` are gone in C++17.**
   OSG 3.6.5 still uses all three. See `wasm/patches/osg-cxx17-compat.patch`.
2. **flex-generated sources use the `register` storage class**, rejected by
   modern clang. Build with `-Wno-register`.
3. **Embedded windows start at 0x0.** `osgViewer::Viewer::setUpViewerAsEmbeddedInWindow`
   leaves the camera aspect ratio as 0/0, which yields a NaN projection matrix:
   geometry is submitted but never lands on screen. Either set
   `camera->setViewport()` / `setProjectionMatrixAsPerspective()` explicitly, or
   resize the embedded window. Confirmed: a magenta clear colour filled the
   canvas while nothing was drawn, proving the failure was the draw path, not
   the context.
4. **`osg::DrawElementsUShort` (indexed/element-buffer draws) fails with
   `GL_INVALID_VALUE` on this OSG + Emscripten + WebGL2 combination.** Switching
   the same geometry to `osg::DrawArrays` renders correctly. This matters a lot:
   terrain and aircraft are indexed meshes, so M2 must resolve the element-buffer
   path before scenery will draw.
5. **`osg_Normal` does not arrive in the vertex shader** on this path; shading
   had to be derived from object-space position. FlightGear's shaders depend on
   normals, so this needs a real fix before materials/lighting can be ported.
6. OSG's install tree ships **no CMake package config files**, so SimGear's
   `find_package(OpenSceneGraph)` must be driven with `CMAKE_PREFIX_PATH`,
   `CMAKE_LIBRARY_PATH` and `CMAKE_INCLUDE_PATH` rather than a config directory.

## Reproduce

```sh
# 1. Toolchain
git clone --depth 1 https://github.com/emscripten-core/emsdk.git
cd emsdk && ./emsdk install latest && ./emsdk activate latest
source ./emsdk_env.sh

# 2. Dependencies (OSG, then SimGear)
wasm/build-deps.sh /root/wasm-build

# 3. Smoke test
wasm/smoke/run.sh
```

`build-deps.sh` installs into `<buildroot>/osg-install` and `<buildroot>/simgear-install`.

## Platform matrix for later milestones

| Capability | State |
|---|---|
| OpenGL ES2 / WebGL2 | works |
| OpenAL audio | Emscripten has an implementation |
| SQLite | compiles; needs OPFS for persistence |
| Threads | needs `SharedArrayBuffer` + COOP/COEP headers |
| Raw TCP/UDP sockets | forbidden in browsers — MP/FGCom/swift need server bridges |
| Qt Widgets/QML | not portable; launcher and dialogs must be rebuilt in Canvas/HTML |
| Sentry | needs rework |

## Milestones — as actually built

The labels drifted from the original plan: these gates are *foundations*, not features.

- **M0** toolchain + OSG GLES2 + one indexed frame in WebGL2 — **passed**
- **M1** property tree + `SGSubsystemMgr` stepping from `requestAnimationFrame` — **passed**
- **M2** `libSimGearScene.a` links and `SGSceneFeatures` initialises — **passed**
- **M3** real fgdata aircraft (`ufo.ac`) streamed over HTTP, textured, rendered — **passed**

Still to do (see `HANDOFF.md` §8 for the order):

- **Terrain** — quad-tree, tiles, pack fetching
- **Application** — compile `src/`, remove Qt (115 files / ~35k lines), replace sockets
- **Threads / WebGPU / performance** — COOP/COEP in production, optional WebGPU path

Note: "M3 passed" does **not** mean input and audio exist.
