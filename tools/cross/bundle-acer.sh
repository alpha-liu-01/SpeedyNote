#!/bin/bash
# Bundles a cross-built binary with the sysroot's libraries and Qt plugins so
# it runs on an older Alpine/postmarketOS device without touching the system.
# Runs inside the cross image; see tools/cross/cross.sh.
#
#   bundle-acer.sh <binary> <out-dir> <install-dir-on-device>
#
# Layout:  <out>/speedynote   (interpreter patched to <install>/lib/ld-musl-aarch64.so.1,
#                              RUNPATH $ORIGIN/lib)
#          <out>/lib/         sysroot libraries + the musl loader
#          <out>/plugins/     Qt plugins
#          <out>/qml/         QML modules, if it uses any
#          <out>/qt.conf      keeps Qt away from the device's own (older) plugins
#          <out>/run.sh       sets the environment and starts the binary
#
# The GPU driver stack (EGL, GLES, gbm, drm, Mesa) is NOT bundled: it must
# come from the device, matching its kernel driver.
set -euo pipefail

BIN=$1
OUT=$2
INSTALL=$3
SYSROOT=${SN_SYSROOT:-/sysroot}
QT_PLUGINS=$SYSROOT/usr/lib/qt6/plugins

EXCLUDE='^(libEGL|libGLESv1_CM|libGLESv2|libGL|libGLX|libOpenGL|libglapi|libgbm|libdrm.*|libgallium.*|libvulkan|libxshmfence)\.so'

rm -rf "$OUT"
mkdir -p "$OUT/lib" "$OUT/plugins" "$OUT/qml"

name=$(basename "$BIN")
cp "$BIN" "$OUT/$name"

# Qt plugins needed on a Wayland session.
for dir in platforms wayland-shell-integration wayland-decoration-client \
           wayland-graphics-integration-client imageformats iconengines \
           platforminputcontexts; do
    [ -d "$QT_PLUGINS/$dir" ] || continue
    mkdir -p "$OUT/plugins/$dir"
    cp -L "$QT_PLUGINS/$dir"/*.so "$OUT/plugins/$dir/" 2>/dev/null || true
done
# Only the Wayland and offscreen platform plugins.
find "$OUT/plugins/platforms" -name '*.so' ! -name '*wayland*' ! -name '*offscreen*' -delete

# With the canvas for Qt Quick: the QML modules it imports
if readelf -d "$BIN" | grep -q libQt6Quick; then
    for m in QtQml QtQuick; do
        mkdir -p "$OUT/qml/$m"
        cp -rL "$SYSROOT/usr/lib/qt6/qml/$m/." "$OUT/qml/$m/"
    done
    for d in Controls Dialogs Effects NativeStyle Particles LocalStorage Pdf Scene2D Scene3D \
             Timeline VectorImage VirtualKeyboard tooling Studio; do
        rm -rf "$OUT/qml/QtQuick/$d"
    done
fi

needed() { readelf -d "$1" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'; }

find_lib() {
    # libproxy keeps its backend in a private dir (reached through its RUNPATH).
    for d in "$SYSROOT/usr/lib" "$SYSROOT/lib" "$SYSROOT/usr/lib/libproxy"; do
        [ -e "$d/$1" ] && { echo "$d/$1"; return 0; }
    done
    return 1
}

declare -A seen
queue=("$OUT/$name")
while IFS= read -r -d '' p; do queue+=("$p"); done < <(find "$OUT/plugins" "$OUT/qml" -name '*.so' -print0)

missing=()
while [ ${#queue[@]} -gt 0 ]; do
    f=${queue[0]}; queue=("${queue[@]:1}")
    for lib in $(needed "$f"); do
        [ -n "${seen[$lib]:-}" ] && continue
        seen[$lib]=1
        case "$lib" in libc.musl-*|ld-musl-*) continue ;; esac
        if [[ $lib =~ $EXCLUDE ]]; then continue; fi
        if src=$(find_lib "$lib"); then
            cp -L "$src" "$OUT/lib/$lib"
            queue+=("$OUT/lib/$lib")
        else
            missing+=("$lib (needed by $(basename "$f"))")
        fi
    done
done

cp -L "$SYSROOT/lib/ld-musl-aarch64.so.1" "$OUT/lib/"

patchelf --set-interpreter "$INSTALL/lib/ld-musl-aarch64.so.1" \
         --set-rpath '$ORIGIN/lib' "$OUT/$name"

cat > "$OUT/qt.conf" <<'EOF'
[Paths]
Prefix=.
Plugins=plugins
QmlImports=qml
EOF

cat > "$OUT/run.sh" <<EOF
#!/bin/sh
# Starts the bundled $name with the bundle's Qt and the device's GPU drivers.
here=\$(cd "\$(dirname "\$0")" && pwd)
export LD_LIBRARY_PATH="\$here/lib"
export QT_PLUGIN_PATH="\$here/plugins"
export QT_QPA_PLATFORM=\${QT_QPA_PLATFORM:-wayland}
# The device's KDE platform theme was built against its own Qt; don't load it.
unset QT_QPA_PLATFORMTHEME QT_STYLE_OVERRIDE
exec "\$here/$name" "\$@"
EOF
chmod +x "$OUT/run.sh"

echo "bundle: $OUT ($(du -sh "$OUT" | cut -f1), $(ls "$OUT/lib" | wc -l) libs)"
if [ ${#missing[@]} -gt 0 ]; then
    echo "not found in the sysroot (must come from the device):"
    printf '  %s\n' "${missing[@]}"
fi
