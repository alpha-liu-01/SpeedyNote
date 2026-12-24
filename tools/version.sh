#!/bin/bash
# Prints the version set in CMakeLists.txt: 2.0.0-alpha1, or 2.0.0 for a release.
# With deb, rpm, arch or apk, as that package format writes it, so that 2.0.0 counts
# as newer than 2.0.0-alpha1.
set -eu

cmake="$(cd "$(dirname "$0")/.." && pwd)/CMakeLists.txt"
number=$(sed -n 's/^project(SpeedyNote VERSION \([0-9][0-9.]*\).*/\1/p' "$cmake")
pre=$(sed -n 's/^set(SPEEDYNOTE_PRERELEASE "\([a-z0-9]*\)").*/\1/p' "$cmake")
if [ -z "$number" ]; then
    echo "ERROR: no version found in $cmake" >&2
    exit 1
fi

case "${1:-}" in
    "")      between="-" ;;
    deb|rpm) between="~" ;;
    arch)    between="" ;;
    apk)     between="_" ;;
    *)       echo "Usage: $0 [deb|rpm|arch|apk]" >&2; exit 1 ;;
esac
echo "${number}${pre:+${between}${pre}}"
