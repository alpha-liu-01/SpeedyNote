#!/bin/bash
# Builds SpeedyNote for x86_64 and runs the GPU suites on Mesa's software
# drivers. Runs inside the speedynote-gpu-test image; see cross.sh gpu-test.
#
# The golden frames, the Qt Quick host and the new UI run at the same time for every API and
# scale, each with its own settings, X server and log; then the widget host, and
# then the other suites, with each renderer. Logs, and the frames
# of failing scenes, go to /out/gpu-test/results.
set -u
cd /src || exit 1

SRC=/src
BUILD=/out/gpu-test/build
RESULTS=/out/gpu-test/results
export CCACHE_DIR=/ccache

if [ ! -f "$BUILD/build.ninja" ]; then
    cmake -S "$SRC" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DENABLE_DEBUG_OUTPUT=ON -DSPEEDYNOTE_GPU_CANVAS=ON \
        -DSPEEDYNOTE_ENABLE_PADDLE_OCR=OFF \
        -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache || exit 1
fi
cmake --build "$BUILD" --parallel "$(nproc)" || exit 1

rm -rf "$RESULTS"
mkdir -p "$RESULTS"

run() {  # <X display> <suite> <api> <scale> [renderer, or own: the canvas on its own surface,
         #                                    or part: frames as a part of someone else's pass]
    local out="$RESULTS/$2-$3-$4x${5:+-$5}" home own=0 part= quick=opengl renderer=${5:-}
    [ "$renderer" = own ] && own=1 renderer=gpu
    [ "$renderer" = part ] && part=1 renderer=
    [ "$3" = vulkan ] && quick=vulkan
    home=$(mktemp -d)
    mkdir -p "$out" "$home/config" "$home/data" "$home/tmp"
    HOME=$home XDG_CONFIG_HOME=$home/config XDG_DATA_HOME=$home/data XDG_RUNTIME_DIR=$home TMPDIR=$home/tmp \
    LP_NUM_THREADS=4 QT_QPA_PLATFORM=xcb QT_SCALE_FACTOR=$4 SPEEDYNOTE_RENDERER=$renderer SPEEDYNOTE_CANVAS_WINDOW=$own \
    SPEEDYNOTE_GPU_TEST_PART=$part QSG_RHI_BACKEND=$quick \
    SPEEDYNOTE_GPU_TEST_API=$3 SPEEDYNOTE_GPU_TEST_VALIDATE=1 SPEEDYNOTE_GPU_GOLDEN_OUT=$out \
        timeout 400 xvfb-run -n "$1" -e "$out/xvfb.txt" -s "-screen 0 2000x1600x24" \
        "$BUILD/speedynote" "--test-$2" > "$out/log.txt" 2>&1
    echo $? > "$out/rc"
}

display=80  # incremented outside the background jobs, whose changes are lost
for scale in 1 1.25 1.5 2; do
    for api in gl vulkan; do
        display=$((display + 1))
        run $display gpu-golden $api $scale &
        [ -n "${SPEEDYNOTE_GEN_GOLDEN:-}" ] && continue
        display=$((display + 1))
        run $display gpu-golden $api $scale part &
        display=$((display + 1))
        run $display quick-host $api $scale &
        display=$((display + 1))
        run $display app-window $api $scale &
        display=$((display + 1))
        run $display app-shell $api $scale &
    done
done
wait
# Not beside the others: it counts what single frames do, which depends on the load
for scale in 1 1.25 1.5 2; do
    display=$((display + 1))
    run $display gpu-host gl $scale &
    display=$((display + 1))
    run $display gpu-host gl $scale own &
done
wait

# Recording frames (cross.sh gpu-record) is about the goldens only
if [ -z "${SPEEDYNOTE_GEN_GOLDEN:-}" ]; then
    # The other suites, with each renderer in a real window system
    for suite in canvas-choice canvas-scene canvas-widgets document input-router linkobject object-locator objectpicture page page-layouts pen-tools \
                 pdf-tiles pdfexporter pdfsearch textboxobject tool-controllers viewport-camera \
                 viewport-unit; do
        for renderer in cpu gpu own; do
            # It draws views that are never shown, which own can't
            [ "$suite-$renderer" = viewport-unit-own ] && continue
            display=$((display + 1))
            run $display $suite gl 1 $renderer &
        done
    done
    wait
fi

failed=0
for out in "$RESULTS"/*/; do
    rc=$(cat "$out/rc")
    printf '%-32s %s\n' "$(basename "$out")" "$([ "$rc" = 0 ] && echo passed || echo "FAILED (exit $rc)")"
    if [ "$rc" != 0 ]; then
        failed=1
        grep -E '^ *FAIL|not caught|vkDebug|fault' "$out/log.txt" | head -20
    fi
done
exit $failed
