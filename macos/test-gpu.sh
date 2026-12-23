#!/bin/bash
# =============================================================================
# Tests the GPU canvas on this Mac (Metal)
# =============================================================================
# Makes a test build in macos/gpu-test/build and compares the GPU canvas with
# the CPU one: first into pictures, then in windows. Leave the Mac alone while
# the windows are open; a covered one gets no frames.
#
# An installed SpeedyNote, its settings and its notebooks are not touched.
#
# Usage (from anywhere; Qt as for compile-mac.sh):
#   ./macos/test-gpu.sh
#
# Output: macos/gpu-test/results, with the pictures of whatever differs
# =============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${ROOT}/macos/gpu-test/build"
RESULTS="${ROOT}/macos/gpu-test/results"

QT="${SPEEDYNOTE_QT_PREFIX:-${HOME}/Qt/6.9.3/macos}"
if [ ! -d "${QT}" ]; then
    QT="$(brew --prefix)/opt/qt@6"
fi
if [ ! -d "${QT}/lib/cmake/Qt6ShaderTools" ]; then
    echo "ERROR: no Qt with ShaderTools at ${QT}; see docs/build_docs/SpeedyNote_Darwin_Build_en.md"
    exit 1
fi
if [ ! -f "${ROOT}/macos/mupdf-build/lib/libmupdf.a" ]; then
    (cd "${ROOT}" && ./macos/build-mupdf.sh)
fi

echo "--- Building with ${QT} ---"
cmake -S "${ROOT}" -B "${BUILD}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="${QT}" \
    -DENABLE_DEBUG_OUTPUT=ON -DSPEEDYNOTE_GPU_CANVAS=ON
cmake --build "${BUILD}" --parallel "$(sysctl -n hw.ncpu)"

rm -rf "${RESULTS}"
mkdir -p "${RESULTS}"
{ sw_vers; sysctl -n machdep.cpu.brand_string; echo "Qt: ${QT}"; } > "${RESULTS}/system.txt"

run() {  # <name> <suite> [golden part]
    local rc=0
    SPEEDYNOTE_RENDERER=gpu SPEEDYNOTE_GPU_GOLDEN_OUT="${RESULTS}/$1" SPEEDYNOTE_GPU_GOLDEN_PART="${3:-}" \
        "${BUILD}/speedynote" "--test-$2" > "${RESULTS}/$1.txt" 2>&1 || rc=$?
    echo "${rc}" > "${RESULTS}/$1.rc"
}

echo "--- Testing ---"
for part in own live shared; do
    run "golden-${part}" gpu-golden "${part}" &
done
wait
for suite in gpu-host canvas-widgets viewport-unit input-router; do
    run "${suite}" "${suite}"
done

failed=0
for rc in "${RESULTS}"/*.rc; do
    name="$(basename "${rc}" .rc)"
    if [ "$(cat "${rc}")" = 0 ]; then
        echo "passed  ${name}"
    else
        failed=1
        echo "FAILED  ${name} (exit $(cat "${rc}"))"
        grep -E '^ *FAIL|FAILED' "${RESULTS}/${name}.txt" | head -10 || true
    fi
done
echo "Results: ${RESULTS}"
exit "${failed}"
