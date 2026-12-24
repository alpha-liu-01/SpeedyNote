# Sourced by build-device.sh and build-sim.sh: sets CMAKE to one that is new enough.
#
# Qt's qt-cmake takes /Applications/CMake.app if there is one, however old, and else
# the first in PATH. Older ones than 3.29 list Qt's frameworks several times, which
# ends in duplicate symbols when ML Kit is linked (see CMakeLists.txt).

CMAKE=""
_found=""
for _candidate in "$(command -v cmake || true)" /opt/homebrew/bin/cmake /usr/local/bin/cmake \
                  /Applications/CMake.app/Contents/bin/cmake; do
    [ -x "${_candidate}" ] || continue
    _version="$("${_candidate}" --version | sed -n 's/^cmake version \([0-9]*\)\.\([0-9]*\).*/\1 \2/p')"
    _major="${_version% *}"
    _minor="${_version#* }"
    [ -n "${_version}" ] || continue
    if [ "${_major}" -gt 3 ] || { [ "${_major}" -eq 3 ] && [ "${_minor}" -ge 29 ]; }; then
        CMAKE="${_candidate}"
        break
    fi
    _found="${_found}  ${_candidate} is ${_major}.${_minor}"$'\n'
done

if [ -z "${CMAKE}" ]; then
    echo "ERROR: CMake 3.29 or newer is needed (brew install cmake)."
    printf '%s' "${_found}"
    exit 1
fi
echo "CMake:   ${CMAKE}"

# What qt-cmake does: find the compiler with Xcode, and Qt with its toolchain file.
# If that fails, the reason is only in CMake's log.
qt_configure() {
    "${CMAKE}" "-DCMAKE_TOOLCHAIN_FILE=${HOME}/Qt/6.9.3/ios/lib/cmake/Qt6/qt.toolchain.cmake" "$@" && return
    echo ""
    echo "Configuring failed. What Xcode said, if anything:"
    grep -hE "error:|not installed|license" CMakeFiles/CMakeConfigureLog.yaml 2>/dev/null \
        | sed 's/^ *//' | sort -u | head -10 || true
    echo "If no compiler was found, Xcode may not be set up yet after an update:"
    echo "  sudo xcodebuild -license accept"
    echo "  sudo xcodebuild -runFirstLaunch"
    echo "  xcodebuild -downloadPlatform iOS"
    exit 1
}
