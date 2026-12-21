#!/usr/bin/env bash
# Builds Ebony-<version>-x86_64.AppImage in the project folder (needs curl, cmake, ninja, Qt 6).
# The Qt libraries and the Wayland platform plugins of this machine are put inside the file.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
WORK="$ROOT/build-appimage"
TOOLS="$WORK/tools"
APPDIR="$WORK/AppDir"
VERSION="$(sed -n 's/^project(ebony VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"

export APPIMAGE_EXTRACT_AND_RUN=1   # works without FUSE
export NO_STRIP=1                   # the bundled strip fails on new binaries (.relr.dyn)
export QMAKE="$(command -v qmake6 || command -v qmake)"
QT_PLUGINS="$("$QMAKE" -query QT_INSTALL_PLUGINS)"

mkdir -p "$TOOLS"
fetch() { [[ -x "$TOOLS/$2" ]] || { curl -fsSL "$1" -o "$TOOLS/$2" && chmod +x "$TOOLS/$2"; }; }
fetch https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage linuxdeploy-x86_64.AppImage
fetch https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage linuxdeploy-plugin-qt-x86_64.AppImage
fetch https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage appimagetool-x86_64.AppImage
export PATH="$TOOLS:$PATH"

cmake -S . -B "$WORK/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$WORK/build"
rm -rf "$APPDIR"
DESTDIR="$APPDIR" cmake --install "$WORK/build"

# 1. the program, Qt and the Qt platform plugins (xcb + Wayland)
# the name of the Wayland plugin depends on the Qt version (libqwayland.so since Qt 6.10)
WL_PLUGINS="$(cd "$QT_PLUGINS/platforms" && ls libqwayland*.so | paste -sd";")"
[[ -n "$WL_PLUGINS" ]] || { echo "No Qt Wayland platform plugin found in $QT_PLUGINS/platforms" >&2; exit 1; }
export EXTRA_PLATFORM_PLUGINS="$WL_PLUGINS;libqoffscreen.so"

# Only the plugins that Qt itself ships: the KDE image plugins (kimg_*) of this system need libraries
# that are not always installed and would make the AppImage huge.
FILTERED="$WORK/qt-plugins"
rm -rf "$FILTERED"; mkdir -p "$FILTERED"
for d in "$QT_PLUGINS"/*/; do
  n="$(basename "$d")"
  if [[ "$n" == imageformats ]]; then
    mkdir "$FILTERED/$n"
    for f in "$d"*; do [[ "$(basename "$f")" == kimg_* ]] || ln -s "$f" "$FILTERED/$n/"; done
  else
    ln -s "${d%/}" "$FILTERED/$n"
  fi
done
cat > "$WORK/qmake-filtered" <<QEOF
#!/usr/bin/env bash
if [[ "\${1:-}" == "-query" && "\${2:-}" == "QT_INSTALL_PLUGINS" ]]; then echo "$FILTERED"
elif [[ "\${1:-}" == "-query" && -z "\${2:-}" ]]; then "$QMAKE" -query | sed "s|^QT_INSTALL_PLUGINS:.*|QT_INSTALL_PLUGINS:$FILTERED|"
else exec "$QMAKE" "\$@"; fi
QEOF
chmod +x "$WORK/qmake-filtered"
export QMAKE="$WORK/qmake-filtered"
linuxdeploy-x86_64.AppImage --appdir "$APPDIR" --plugin qt \
  -e "$APPDIR/usr/bin/ebony" \
  -d "$APPDIR/usr/share/applications/ebony.desktop" \
  -i "$APPDIR/usr/share/icons/hicolor/scalable/apps/ebony.svg"

# 2. the Wayland helper plugins that the Qt plugin does not copy, with their libraries
for d in wayland-decoration-client wayland-graphics-integration-client wayland-shell-integration; do
  [[ -d "$QT_PLUGINS/$d" ]] && cp -r "$QT_PLUGINS/$d" "$APPDIR/usr/plugins/"
done
args=()
for d in "$APPDIR"/usr/plugins/wayland-*; do [[ -d "$d" ]] && args+=(--deploy-deps-only "$d"); done
[[ ${#args[@]} -gt 0 ]] && linuxdeploy-x86_64.AppImage --appdir "$APPDIR" "${args[@]}"

# 3. the compositor connection must come from the system: a bundled libwayland breaks new Mesa
rm -f "$APPDIR"/usr/lib/libwayland-*.so*

# 4. pack
OUT="$ROOT/Ebony-$VERSION-x86_64.AppImage"
ARCH=x86_64 appimagetool-x86_64.AppImage "$APPDIR" "$OUT"
echo "Built: $OUT"
