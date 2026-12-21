#!/bin/bash
# Builds SpeedyNote for x86_64 and runs the GPU suites on Mesa's software
# drivers. Runs inside the speedynote-gpu-test image; see cross.sh gpu-test.
#
# Every suite x API x scale runs at the same time (the golden suite once per
# renderer), each with its own settings, X server and log. Logs, and the frames
# of failing scenes, go to /out/gpu-test/results.
set -u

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

run() {  # <X display> <suite> <api> <scale> [renderer]
    local out="$RESULTS/$2${5:+-$5}-$3-$4x" home
    home=$(mktemp -d)
    mkdir -p "$out" "$home/config" "$home/data"
    HOME=$home XDG_CONFIG_HOME=$home/config XDG_DATA_HOME=$home/data XDG_RUNTIME_DIR=$home \
    LP_NUM_THREADS=4 QT_QPA_PLATFORM=xcb QT_SCALE_FACTOR=$4 \
    SPEEDYNOTE_GPU_TEST_API=$3 SPEEDYNOTE_GPU_TEST_VALIDATE=1 SPEEDYNOTE_GPU_GOLDEN_OUT=$out \
    SPEEDYNOTE_GPU_GOLDEN_ONLY=${5:-} \
        timeout 180 xvfb-run -n "$1" -e "$out/xvfb.txt" -s "-screen 0 2000x1600x24" \
        "$BUILD/speedynote" "--test-$2" > "$out/log.txt" 2>&1
    echo $? > "$out/rc"
}

display=80  # incremented outside the background jobs, whose changes are lost
for scale in 1 1.25 2; do
    for api in gl vulkan; do
        for renderer in rhi painter; do
            display=$((display + 1))
            run $display gpu-golden $api $scale $renderer &
        done
    done
    display=$((display + 1))
    run $display gpu-host gl $scale &
done
wait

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
