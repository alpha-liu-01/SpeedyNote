#!/usr/bin/env bash
# ============================================================================
# SpeedyNote iOS Simulator Build Script
# ============================================================================
# Configures and builds SpeedyNote for the iOS Simulator using Qt 6.9.3.
#
# Prerequisites:
#   - Qt 6.9.3 for iOS installed at ~/Qt/6.9.3/ios/
#   - Xcode 15+ with iOS Simulator runtime
#   - MuPDF cross-compiled (run ios/build-mupdf.sh first)
#
# Usage:
#   cd <SpeedyNote root>
#   ./ios/build-sim.sh            # configure + build
#   ./ios/build-sim.sh --clean    # wipe build dir, then configure + build
#   ./ios/build-sim.sh --rebuild  # skip configure, just rebuild
# ============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/ios/build-sim"
QT_CMAKE="${HOME}/Qt/6.9.3/ios/bin/qt-cmake"
MUPDF_DIR="${PROJECT_ROOT}/ios/mupdf-build-sim"
# Qt 6.9.3's iOS kit has x86_64=IOSSIMULATOR and arm64=IOS (device) in its
# fat binaries — no arm64-simulator slice. Must target x86_64 even on Apple
# Silicon (runs under Rosetta in the simulator).
SIM_ARCH="x86_64"

# ---------- Argument parsing ----------
CLEAN=false
REBUILD=false

for arg in "$@"; do
    case "$arg" in
        --clean)  CLEAN=true ;;
        --rebuild) REBUILD=true ;;
        -h|--help)
            echo "Usage: $0 [--clean] [--rebuild]"
            echo "  --clean    Remove build directory before configuring"
            echo "  --rebuild  Skip configure step, just rebuild"
            exit 0
            ;;
        *) echo "Unknown argument: $arg"; exit 1 ;;
    esac
done

# ---------- Preflight checks ----------
echo "=== SpeedyNote iOS Simulator Build (${SIM_ARCH}) ==="
echo ""

if [ ! -f "${QT_CMAKE}" ]; then
    echo "ERROR: Qt 6.9.3 for iOS not found at ${QT_CMAKE}"
    echo "Install it via aqtinstall or the Qt Online Installer."
    echo "See docs/private/IPADOS_PHASE1_QT_SETUP.md for instructions."
    exit 1
fi

# The canvas needs it. Better to know now than after CMake has begun. The package
# belongs to the target's Qt, the shader compiler to the host's.
if [ ! -d "${HOME}/Qt/6.9.3/ios/lib/cmake/Qt6ShaderTools" ] || [ ! -x "${HOME}/Qt/6.9.3/macos/bin/qsb" ]; then
    echo "ERROR: Qt ShaderTools not found in ~/Qt/6.9.3 (ios and macos). The GPU canvas needs it."
    echo "To add it to the Qt that is there:"
    echo "  aqt install-qt mac ios 6.9.3 --autodesktop -m qtshadertools --noarchives -O ~/Qt"
    exit 1
fi

if [ ! -f "${MUPDF_DIR}/lib/libmupdf.a" ]; then
    echo "ERROR: MuPDF (simulator) not found at ${MUPDF_DIR}/lib/libmupdf.a"
    echo "Run: ./ios/build-mupdf.sh --simulator"
    exit 1
fi

if [ ! -f "${PROJECT_ROOT}/ios/Info.plist" ]; then
    echo "ERROR: ios/Info.plist not found."
    exit 1
fi

source "${SCRIPT_DIR}/find-cmake.sh"

# ---------- Clean if requested ----------
if [ "${CLEAN}" = true ]; then
    echo "Cleaning build directory..."
    rm -rf "${BUILD_DIR}"
fi

# CMake remembers paths inside Xcode's SDK. After an update of Xcode they are gone,
# and it says that GLESv2, and so Qt6Gui, can't be found.
XCODE_STAMP="${BUILD_DIR}/xcode-version.txt"
XCODE_VERSION="$(xcodebuild -version)"
if [ -f "${BUILD_DIR}/CMakeCache.txt" ] \
    && [ "$(cat "${XCODE_STAMP}" 2>/dev/null || true)" != "${XCODE_VERSION}" ]; then
    echo "The build directory is from another Xcode; starting over."
    rm -rf "${BUILD_DIR}"
    REBUILD=false
fi

mkdir -p "${BUILD_DIR}"
echo "${XCODE_VERSION}" > "${XCODE_STAMP}"

# ---------- Compile translations ----------
# resources.qrc references resources/translations/app_*.qm at source-tree paths,
# so the .qm files must exist there when rcc runs as part of the Xcode build.
# Globbing all app_*.ts means newly-added languages are picked up automatically.
HOST_LRELEASE="${HOME}/Qt/6.9.3/macos/bin/lrelease"
if [ ! -x "${HOST_LRELEASE}" ]; then
    HOST_LRELEASE="$(command -v lrelease || true)"
fi
if [ -n "${HOST_LRELEASE}" ] && [ -x "${HOST_LRELEASE}" ]; then
    echo ""
    echo "--- Compiling translations (${HOST_LRELEASE}) ---"
    for ts in "${PROJECT_ROOT}"/resources/translations/app_*.ts; do
        [ -f "${ts}" ] || continue
        "${HOST_LRELEASE}" "${ts}"
    done
else
    echo "WARNING: lrelease not found; relying on committed .qm files"
fi

# ---------- Configure (unless --rebuild) ----------
if [ "${REBUILD}" = false ]; then
    echo ""
    echo "--- Configuring with qt-cmake (Xcode generator) ---"
    echo ""
    cd "${BUILD_DIR}"
    qt_configure -GXcode \
        -DCMAKE_BUILD_TYPE=Debug \
        -DSPEEDYNOTE_GPU_CANVAS=ON \
        -DCMAKE_OSX_SYSROOT=iphonesimulator \
        -DCMAKE_OSX_ARCHITECTURES="${SIM_ARCH}" \
        -DMUPDF_INCLUDE_DIR="${MUPDF_DIR}/include" \
        -DMUPDF_LIBRARIES="${MUPDF_DIR}/lib/libmupdf.a;${MUPDF_DIR}/lib/libmupdf-third.a" \
        "${PROJECT_ROOT}"
fi

# ---------- Build for Simulator ----------
echo ""
echo "--- Building for iOS Simulator ---"
echo ""
cd "${BUILD_DIR}"

# -sdk iphonesimulator tells xcodebuild to target the Simulator
# -allowProvisioningUpdates silenced if no signing identity
"${CMAKE}" --build . --config Debug -- \
    -sdk iphonesimulator \
    -arch "${SIM_ARCH}" \
    -quiet

echo ""
echo "=== Build complete ==="

# Find the .app bundle
APP_PATH="${BUILD_DIR}/Debug-iphonesimulator/speedynote.app"
if [ -d "${APP_PATH}" ]; then
    echo "App bundle: ${APP_PATH}"
    echo ""
    echo "To install and run in Simulator:"
    echo "  ./ios/run-sim.sh"
else
    echo "WARNING: Expected app bundle not found at ${APP_PATH}"
    echo "Check build output above for errors."
    # Try to find it
    find "${BUILD_DIR}" -name "*.app" -type d 2>/dev/null | head -3
fi
