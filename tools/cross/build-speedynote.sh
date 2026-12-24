#!/bin/sh
# Cross-builds SpeedyNote for aarch64 musl. Runs inside the cross image; see
# tools/cross/cross.sh for the host-side wrapper.
#
#   SRC    source tree (read-only mount)        default /src
#   BUILD  build directory (host volume)        default /build
#   Extra arguments go to the first cmake configure.
set -eu

SRC=${SRC:-/src}
BUILD=${BUILD:-/build}
export CCACHE_DIR=${CCACHE_DIR:-/ccache}
export CCACHE_BASEDIR=${SRC}

if [ ! -f "$BUILD/CMakeCache.txt" ]; then
    # -gline-tables-only: enough for perf and addr2line on the device, and
    # keeps the binary small enough to copy on every iteration.
    cmake -S "$SRC" -B "$BUILD" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE=/src/tools/cross/aarch64-alpine.cmake \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_FLAGS=-gline-tables-only \
        -DCMAKE_CXX_FLAGS=-gline-tables-only \
        -DCMAKE_C_COMPILER_LAUNCHER=ccache \
        -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
        -DENABLE_BENCHMARK=ON \
        -DSPEEDYNOTE_ENABLE_PADDLE_OCR=OFF \
        "$@"
fi

cmake --build "$BUILD" --parallel "$(nproc)"
