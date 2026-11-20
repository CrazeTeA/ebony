#!/usr/bin/env bash
# Собирает релизную версию и ставит её в ~/.local: после этого Ebony запускается из лаунчера.
set -euo pipefail
cd "$(dirname "$0")/.."
PREFIX="$HOME/.local"
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build build-release --target install
update-desktop-database "$PREFIX/share/applications" 2>/dev/null || true
echo "Ebony installed: $PREFIX/bin/ebony"
