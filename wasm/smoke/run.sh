#!/usr/bin/env bash
#
# Build and serve the M0 smoke test.
#
# Usage: wasm/smoke/run.sh [<buildroot>]
#
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILDROOT="${1:-$HOME/wasm-build}"
OSG_PREFIX="$BUILDROOT/osg-install"
OUT="$BUILDROOT/smoke"

if ! command -v em++ >/dev/null 2>&1; then
    echo "error: em++ not on PATH; source \$EMSDK/emsdk_env.sh first" >&2
    exit 1
fi
if [ ! -f "$OSG_PREFIX/lib/libosg.a" ] && [ ! -f "$OSG_PREFIX/lib64/libosg.a" ]; then
    echo "error: OSG wasm install not found at $OSG_PREFIX (run wasm/build-deps.sh)" >&2
    exit 1
fi

OSG_LIBDIR="$OSG_PREFIX/lib"
[ -d "$OSG_PREFIX/lib64" ] && OSG_LIBDIR="$OSG_PREFIX/lib64"

mkdir -p "$OUT"

# SDL2 provides the window + GL context. MAX_WEBGL_VERSION=2 asks the browser
# for WebGL2; GLES2-profile OSG code paths remain valid on a WebGL2 context.
LINK_FLAGS=(
    -sUSE_SDL=2
    -sUSE_ZLIB=1 -sUSE_LIBPNG=1 -sUSE_LIBJPEG=1 -sUSE_FREETYPE=1
    -sMIN_WEBGL_VERSION=2
    -sMAX_WEBGL_VERSION=2
    -sALLOW_MEMORY_GROWTH=1
    -sINITIAL_MEMORY=268435456
    -sSTACK_SIZE=5242880
    -sFORCE_FILESYSTEM=1
    -sEXPORTED_RUNTIME_METHODS=ccall,cwrap
    --shell-file "$HERE/index.html"
    -O2
)

echo "== compiling smoke.cxx"
em++ "$HERE/smoke.cxx" \
    "${LINK_FLAGS[@]}" \
    -I"$OSG_PREFIX/include" \
    -L"$OSG_LIBDIR" \
    -o "$OUT/smoke.html" \
    -DGL_GLEXT_PROTOTYPES \
    -lOsgViewer -losgDB -losgGA -losgUtil -losgText -losg -lOpenThreads

echo "== built: $OUT/smoke.html"
echo "== serving on http://127.0.0.1:8099/smoke.html"
cd "$OUT"
exec python3 -m http.server 8099 --bind 127.0.0.1
