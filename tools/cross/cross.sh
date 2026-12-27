#!/bin/bash
# Host-side entry point for aarch64 musl cross builds (R3.1).
#
#   tools/cross/cross.sh image             build the cross image (Qt 6.12)
#   tools/cross/cross.sh build [cmake args] incremental SpeedyNote build
#   tools/cross/cross.sh bundle            bundle the binary with its libraries
#   tools/cross/cross.sh deploy            copy the bundle to the device (SN_DEVICE=user@host)
#   tools/cross/cross.sh smoke             build, bundle and deploy tools/cross/smoke
#   tools/cross/cross.sh probe             build, bundle and deploy tools/gpu-probe
#   tools/cross/cross.sh gpu-test          x86_64 build; run --test-gpu-golden and
#                                          --test-gpu-host on Mesa's software drivers,
#                                          and the other suites with each renderer
#   tools/cross/cross.sh gpu-record        the same, but record the GPU's frames in
#                                          tests/viewport/golden/gpu (see there)
#   tools/cross/cross.sh shell             a shell in the cross image
#
# Environment:
#   SN_CROSS_DIR    output root            default <repo>/build-cross
#   SN_CROSS_IMAGE  the cross image         default speedynote-cross-aarch64
#   SN_DEVICE       ssh target for deploy  (required for deploy/smoke)
#   SN_DEVICE_DIR   absolute install dir   default /home/user/sn-bench/qt612
#
# Nothing outside SN_DEVICE_DIR is written on the device.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${SN_CROSS_DIR:-$ROOT/build-cross}
IMAGE=${SN_CROSS_IMAGE:-speedynote-cross-aarch64}
DEVICE_DIR=${SN_DEVICE_DIR:-/home/user/sn-bench/qt612}

mkdir -p "$OUT/build" "$OUT/ccache" "$OUT/smoke-build"

run() {
    docker run --rm --platform linux/amd64 \
        --user "$(id -u):$(id -g)" -e HOME=/tmp \
        -v "$ROOT:/src:ro" -v "$OUT:/out" \
        -v "$OUT/build:/build" -v "$OUT/ccache:/ccache" \
        "$IMAGE" "$@"
}

deploy_dir() {  # <local dir> <remote dir>
    : "${SN_DEVICE:?set SN_DEVICE=user@host}"
    ssh "$SN_DEVICE" "sh -c 'rm -rf \"$2.new\" && mkdir -p \"$2.new\"'" < /dev/null
    tar -C "$1" -cf - . | ssh "$SN_DEVICE" "sh -c 'tar -C \"$2.new\" -xf - && rm -rf \"$2\" && mv \"$2.new\" \"$2\"'"
    echo "deployed to $SN_DEVICE:$2"
}

cmd=${1:-}; shift || true
case "$cmd" in
    image)
        docker build --platform linux/amd64 -t "$IMAGE" \
            -f "$ROOT/tools/cross/Dockerfile.alpine-edge-cross" "$ROOT/tools/cross"
        ;;
    build)
        run sh /src/tools/cross/build-speedynote.sh "$@"
        ;;
    bundle)
        run bash /src/tools/cross/bundle-acer.sh /build/speedynote /out/bundle "$DEVICE_DIR"
        ;;
    deploy)
        deploy_dir "$OUT/bundle" "$DEVICE_DIR"
        ;;
    smoke|probe)
        if [ "$cmd" = smoke ]; then dir=tools/cross/smoke; exe=sn-cross-smoke
        else dir=tools/gpu-probe; exe=sn-gpu-probe; fi
        run sh -c "cmake -S /src/$dir -B /out/$cmd-build -G Ninja \
                     -DCMAKE_TOOLCHAIN_FILE=/src/tools/cross/aarch64-alpine.cmake \
                     -DCMAKE_BUILD_TYPE=Release && cmake --build /out/$cmd-build"
        run bash /src/tools/cross/bundle-acer.sh "/out/$cmd-build/$exe" "/out/$cmd-bundle" \
            "$DEVICE_DIR-$cmd"
        if [ -n "${SN_DEVICE:-}" ]; then deploy_dir "$OUT/$cmd-bundle" "$DEVICE_DIR-$cmd"; fi
        ;;
    gpu-test|gpu-record)
        docker build -q --platform linux/amd64 -t speedynote-gpu-test \
            -f "$ROOT/tools/cross/Dockerfile.gpu-test" "$ROOT/tools/cross" > /dev/null
        mkdir -p "$OUT/gpu-test"
        RECORDS=tests/viewport/golden/gpu
        docker run --rm --platform linux/amd64 --user "$(id -u):$(id -g)" -e HOME=/tmp \
            -v "$ROOT:/src:ro" -v "$OUT:/out" -v "$OUT/ccache:/ccache" \
            $([ "$cmd" = gpu-record ] && echo "-v $ROOT/$RECORDS:/src/$RECORDS -e SPEEDYNOTE_GEN_GOLDEN=1") \
            speedynote-gpu-test bash /src/tools/cross/gpu-test.sh
        ;;
    shell)
        docker run --rm -it --platform linux/amd64 \
            -v "$ROOT:/src:ro" -v "$OUT:/out" -v "$OUT/build:/build" -v "$OUT/ccache:/ccache" \
            "$IMAGE" bash
        ;;
    *)
        sed -n '2,22p' "$0"; exit 1
        ;;
esac
