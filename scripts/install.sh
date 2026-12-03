#!/usr/bin/env bash
# Builds the release version and installs it into ~/.local, after which Ebony starts from the launcher.
#   scripts/install.sh            build + install
#   scripts/install.sh --default  also make Ebony the default file manager for folders
set -euo pipefail
cd "$(dirname "$0")/.."
PREFIX="$HOME/.local"
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build build-release --target install

# The launcher may not have ~/.local/bin in its PATH: the shortcut points to the binary directly.
DESKTOP="$PREFIX/share/applications/ebony.desktop"
sed -i "s|^Exec=ebony|Exec=$PREFIX/bin/ebony|" "$DESKTOP"
SERVICE="$PREFIX/share/dbus-1/services/org.freedesktop.FileManager1.service"
sed -i "s|^Exec=.*|Exec=$PREFIX/bin/ebony|" "$SERVICE"
CHOOSER="$PREFIX/share/dbus-1/services/org.freedesktop.impl.portal.desktop.ebony.service"
sed -i "s|^Exec=.*|Exec=$PREFIX/bin/ebony --portal-backend|" "$CHOOSER"
update-desktop-database "$PREFIX/share/applications" 2>/dev/null || true
echo "Ebony installed: $PREFIX/bin/ebony"

if [[ "${1:-}" == "--default" ]]; then
  echo "Previous default for folders: $(xdg-mime query default inode/directory || true)"
  xdg-mime default ebony.desktop inode/directory
  echo "Default for folders is now: $(xdg-mime query default inode/directory)"
fi