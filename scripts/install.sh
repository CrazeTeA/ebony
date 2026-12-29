#!/usr/bin/env bash
# Builds the release version and installs it. Without options it goes into ~/.local, after which Ebony starts from the launcher.
#   scripts/install.sh              build + install into ~/.local
#   scripts/install.sh --system     build + install into /usr/local (root is asked only for the install step)
#   scripts/install.sh --uninstall  remove what the same mode installed (add --system for /usr/local)
#   scripts/install.sh --default    also make Ebony the default file manager for folders
set -euo pipefail
cd "$(dirname "$0")/.."

SYSTEM=0
UNINSTALL=0
DEFAULT=0
for arg in "$@"; do
  case "$arg" in
    --system) SYSTEM=1 ;;
    --uninstall) UNINSTALL=1 ;;
    --default) DEFAULT=1 ;;
    *) echo "Unknown option: $arg" >&2; exit 2 ;;
  esac
done

ROOT=()
if [[ $SYSTEM -eq 1 ]]; then
  PREFIX=/usr/local
  BUILD=build-system
  if [[ $EUID -ne 0 ]]; then
    if command -v sudo >/dev/null 2>&1; then
      ROOT=(sudo)
    elif command -v pkexec >/dev/null 2>&1; then
      ROOT=(pkexec)
    else
      echo "The system-wide install needs sudo or pkexec" >&2
      exit 1
    fi
  fi
else
  PREFIX="$HOME/.local"
  BUILD=build-release
fi
as_root() { "${ROOT[@]+"${ROOT[@]}"}" "$@"; }

if [[ $UNINSTALL -eq 1 ]]; then
  MANIFEST="$BUILD/install_manifest.txt"
  if [[ ! -f "$MANIFEST" ]]; then
    echo "No $MANIFEST: nothing was installed from this directory in this mode" >&2
    exit 1
  fi
  as_root xargs -d '\n' rm -fv -- < "$MANIFEST"
  rm -f "$MANIFEST"
  update-desktop-database "$PREFIX/share/applications" 2>/dev/null || true
  echo "Ebony removed from $PREFIX"
  exit 0
fi

cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build "$BUILD"
as_root cmake --install "$BUILD"

# The launcher may not have the prefix in its PATH: the shortcut points to the binary directly.
DESKTOP="$PREFIX/share/applications/ebony.desktop"
as_root sed -i "s|^Exec=ebony|Exec=$PREFIX/bin/ebony|" "$DESKTOP"
update-desktop-database "$PREFIX/share/applications" 2>/dev/null || true
echo "Ebony installed: $PREFIX/bin/ebony"

if [[ $DEFAULT -eq 1 ]]; then
  echo "Previous default for folders: $(xdg-mime query default inode/directory || true)"
  xdg-mime default ebony.desktop inode/directory
  echo "Default for folders is now: $(xdg-mime query default inode/directory)"
fi
