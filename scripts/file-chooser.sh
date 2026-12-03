#!/usr/bin/env bash
# Makes Ebony the file chooser of the desktop portal (the open / save dialogs of other programs).
#   scripts/file-chooser.sh on    use Ebony
#   scripts/file-chooser.sh off   remove the line again
set -euo pipefail
KEY="org.freedesktop.impl.portal.FileChooser"
CFG="${XDG_CONFIG_HOME:-$HOME/.config}"
USER_DIR="$CFG/xdg-desktop-portal"

# The file xdg-desktop-portal reads now: the first existing one, from the most important place to the least.
IFS=: read -ra xcd <<< "${XDG_CONFIG_DIRS:-/etc/xdg}"
IFS=: read -ra xdd <<< "${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
IFS=: read -ra desktops <<< "${XDG_CURRENT_DESKTOP:-}"
dirs=("$CFG" "${xcd[@]}" /etc "${XDG_DATA_HOME:-$HOME/.local/share}" "${xdd[@]}" /usr/share)
names=()
for d in "${desktops[@]}"; do [[ -n "$d" ]] && names+=("${d,,}-portals.conf"); done
names+=("portals.conf")
effective=""
for dir in "${dirs[@]}"; do
  for n in "${names[@]}"; do
    if [[ -f "$dir/xdg-desktop-portal/$n" ]]; then effective="$dir/xdg-desktop-portal/$n"; break 2; fi
  done
done

# Sets (value) or removes (empty value) KEY in the [preferred] group of a file.
set_key() {
  awk -v key="$KEY" -v val="$2" '
    BEGIN { done = 0; inpref = 0; seen = 0 }
    /^\[/ { if (inpref && !done && val != "") { print key "=" val; done = 1 }
            inpref = ($0 == "[preferred]"); if (inpref) seen = 1 }
    inpref && index($0, key) == 1 && substr($0, length(key) + 1) ~ /^[ \t]*=/ {
      if (val != "" && !done) { print key "=" val; done = 1 }
      next }
    { print }
    END { if (val != "" && !done) { if (!seen) print "[preferred]"; print key "=" val } }
  ' "$1" > "$1.tmp" && mv "$1.tmp" "$1"
}

mkdir -p "$USER_DIR"
if [[ "$effective" == "$USER_DIR/"* ]]; then
  target="$effective"
elif [[ -n "$effective" ]]; then
  target="$USER_DIR/$(basename "$effective")"
  cp "$effective" "$target"
else
  target="$USER_DIR/portals.conf"
  printf '[preferred]\ndefault=*\n' > "$target"
fi
[[ -f "$target.ebony-backup" ]] || cp "$target" "$target.ebony-backup"

case "${1:-}" in
  on)  set_key "$target" "ebony" ;;
  off) set_key "$target" "" ;;
  *)   echo "usage: $0 on|off" >&2; exit 1 ;;
esac
echo "Changed: $target (a copy of the old one: $target.ebony-backup)"
systemctl --user restart xdg-desktop-portal 2>/dev/null || true