# Browser / WebAssembly port — M0: toolchain proof

This directory holds the scaffolding for building FlightGear for the web
(WebAssembly + WebGL2/GLES2, WebGPU via Emscripten's GLES translation layer).

**Status: M0 in progress.** Nothing from `flightgear/` is compiled yet. The goal of M0
is narrow and deliberate:

> Prove that the exact dependency stack FlightGear needs — Emscripten →
> OpenSceneGraph (GLES2 profile) → SimGear — cross-compiles to wasm and renders a
> scene-graph frame in a browser.

Until that is green, no amount of FlightGear source editing is testable.

## Why the order is forced

`src/` cannot link on its own:

- **670 of 900** C++ files include `simgear/` headers, so SimGear must build first.
- SimGear depends on OpenSceneGraph.
- Therefore the chain is **Emscripten → OSG → SimGear → flightgear**.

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

## Milestones

- **M0** toolchain + OSG + SimGear build, one frame rendered ← *here*
- **M1** headless property tree + FDM stepping driven by `requestAnimationFrame`
- **M2** WebGL2 terrain + aircraft
- **M3** input, controls, audio
- **M4** fgdata streaming, aircraft/scenery packs, HTML launcher
- **M5** instruments, autopilot, ATC, AI, multiplayer bridge
- **M6** threads, WebGPU path, performance, parity checklist
