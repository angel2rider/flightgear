#!/usr/bin/env bash
#
# Cross-compile OpenSceneGraph and SimGear to WebAssembly for the FlightGear
# browser port (M0).
#
# Usage:  wasm/build-deps.sh <buildroot> [<path-to-osg-src>] [<path-to-simgear-src>]
#
#   <buildroot>        where build trees and installs are written (e.g. /root/wasm-build)
#   <path-to-osg-src>  default: $HOME/osg
#   <path-to-simgear-src> default: $HOME/simgear
#
# Requires $EMSDK to be set and emcc on PATH (source emsdk_env.sh first).
#
set -euo pipefail

BUILDROOT="${1:-$HOME/wasm-build}"
OSG_SRC="${2:-$HOME/osg}"
SIMGEAR_SRC="${3:-$HOME/simgear}"

if ! command -v emcc >/dev/null 2>&1; then
    echo "error: emcc not on PATH; source \$EMSDK/emsdk_env.sh first" >&2
    exit 1
fi
if [ ! -d "$OSG_SRC/src/osg" ]; then
    echo "error: OSG source not found at $OSG_SRC" >&2
    exit 1
fi
if [ ! -d "$SIMGEAR_SRC/simgear" ]; then
    echo "error: SimGear source not found at $SIMGEAR_SRC" >&2
    exit 1
fi

mkdir -p "$BUILDROOT"
EMCC_VERSION="$(emcc --version | head -1)"
echo "== Emscripten: $EMCC_VERSION"
echo "== OSG source:  $OSG_SRC"
echo "== SimGear:     $SIMGEAR_SRC"
echo "== Build root:  $BUILDROOT"

# ---------------------------------------------------------------------------
# Emscripten port flags shared by C and C++. Emscripten resolves these at link
# time; passing them at compile time too is harmless and keeps object files
# consistent.
# ---------------------------------------------------------------------------
PORT_FLAGS="-sUSE_ZLIB=1 -sUSE_LIBPNG=1 -sUSE_LIBJPEG=1 -sUSE_FREETYPE=1 -sUSE_SDL=2"

# ---------------------------------------------------------------------------
# 1. OpenSceneGraph, GLES2 profile
# ---------------------------------------------------------------------------
OSG_BUILD="$BUILDROOT/osg"
OSG_PREFIX="$BUILDROOT/osg-install"

if [ ! -f "$OSG_PREFIX/lib/libosg.a" ]; then
    echo "== configuring OpenSceneGraph"
    mkdir -p "$OSG_BUILD"
    (
        cd "$OSG_BUILD"
        emcmake cmake "$OSG_SRC" \
            -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INSTALL_PREFIX="$OSG_PREFIX" \
            -DOPENGL_PROFILE=GLES2 \
            -DOSG_WINDOWING_SYSTEM=None \
            -DEGL_LIBRARY=GL \
            -DOSG_GL1_AVAILABLE=OFF \
            -DOSG_GL2_AVAILABLE=OFF \
            -DOSG_GLES1_AVAILABLE=OFF \
            -DOSG_GLES2_AVAILABLE=ON \
            -DOSG_GLES3_AVAILABLE=OFF \
            -DBUILD_OSG_APPLICATIONS=OFF \
            -DBUILD_OSG_EXAMPLES=OFF \
            -DDYNAMIC_OPENSCENEGRAPH=OFF \
            -DDYNAMIC_OPENTHREADS=OFF \
            -D_OPENTHREADS_ATOMIC_USE_GCC_BUILTINS_EXITCODE=0 \
            -DCMAKE_DISABLE_FIND_PACKAGE_CURL=1 \
            -DCMAKE_DISABLE_FIND_PACKAGE_DCMTK=1 \
            -DCMAKE_DISABLE_FIND_PACKAGE_GStreamer=1 \
            -DCMAKE_DISABLE_FIND_PACKAGE_Jasper=1 \
            -DCMAKE_DISABLE_FIND_PACKAGE_FFmpeg=1 \
            -DCMAKE_DISABLE_FIND_PACKAGE_GLIB=1 \
            -DCMAKE_DISABLE_FIND_PACKAGE_TIFF=1 \
            -DCMAKE_DISABLE_FIND_PACKAGE_GDAL=1 \
            -DCMAKE_C_FLAGS="-O2 $PORT_FLAGS" \
            -DCMAKE_CXX_FLAGS="-O2 $PORT_FLAGS"
    )
    echo "== building OpenSceneGraph"
    ninja -C "$OSG_BUILD" -j"$(nproc)"
    ninja -C "$OSG_BUILD" install
else
    echo "== OpenSceneGraph already installed at $OSG_PREFIX"
fi

# ---------------------------------------------------------------------------
# 2. SimGear
#
# SimGear carries the parts of the stack that browsers do not provide:
# OpenThreads threading, the POSIX socket layer, and SQLite-backed nav data.
# Expect to patch this step before it is green.
# ---------------------------------------------------------------------------
SIMGEAR_BUILD="$BUILDROOT/simgear"
SIMGEAR_PREFIX="$BUILDROOT/simgear-install"

if [ ! -f "$SIMGEAR_PREFIX/lib/libSimGearCore.a" ]; then
    echo "== configuring SimGear"
    mkdir -p "$SIMGEAR_BUILD"
    (
        cd "$SIMGEAR_BUILD"
        emcmake cmake "$SIMGEAR_SRC" \
            -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INSTALL_PREFIX="$SIMGEAR_PREFIX" \
            -DCMAKE_PREFIX_PATH="$OSG_PREFIX" \
            -DOpenSceneGraph_DIR="$OSG_PREFIX/lib64/cmake/OpenSceneGraph" \
            -DENABLE_SIMGEAR_EXPERIMENTAL=OFF \
            -DSYSTEM_EXPAT=OFF \
            -DSYSTEM_UDNS=OFF \
            -DSYSTEM_SQLITE=OFF \
            -DCMAKE_C_FLAGS="-O2 $PORT_FLAGS" \
            -DCMAKE_CXX_FLAGS="-O2 $PORT_FLAGS"
    )
    echo "== building SimGear"
    ninja -C "$SIMGEAR_BUILD" -j"$(nproc)"
    ninja -C "$SIMGEAR_BUILD" install
else
    echo "== SimGear already installed at $SIMGEAR_PREFIX"
fi

echo
echo "== M0 dependency build complete"
echo "   OSG:     $OSG_PREFIX"
echo "   SimGear: $SIMGEAR_PREFIX"
