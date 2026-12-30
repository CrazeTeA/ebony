# Ebony: plans

Versions follow semantic versioning: new features raise the second number (1.4.0), fixes the third (1.3.1).
The first number changes only when something that worked before stops working (an old `ebony.conf`,
an old plugin, a key binding that was taken away).

## 1.4.0: drives

- [x] Removable drives (flash drives): show them in the sidebar, mount on click, safe removal
      (unmount and power off) from the sidebar and the context menu, through udisks2.
- [x] Hot plug: a drive appears and disappears without a restart (the 4 s poll can become D-Bus signals).

- [x] System-wide install: `scripts/install.sh --system` puts the binary into `/usr/local/bin` (not `/bin`:
      that directory belongs to the package manager), with the desktop file, the icon and the translations
      under `/usr/local/share`. Asks for root (`sudo` or `pkexec`) only for this mode; the default install
      stays in `~/.local`. An uninstall mode removes the same files.

## 1.5.0: plugins and the cloud

- [x] Refresh the folder: a button and a key binding (`F5`, maybe `Ctrl+R`) that read the current folder again,
      also in the context menu and the command palette. First check where the list misses changes
      (network shares, FUSE and cloud mounts), because the cloud section will need this most.
- [ ] Luau as a new language for plugins, next to the existing one. Old plugins must keep working,
      otherwise this is a 2.0.0 change.
- [ ] Cloud section: not only rclone. A provider layer with rclone first (list, mount, unmount of remotes),
      then other services behind the same interface.
- [ ] Decide: does Ebony mount a remote itself on click, or only show what is mounted already;
      is the mount kept after Ebony is closed.

## Open questions

- [ ] Does one of the items above change a setting or a plugin format in a way that breaks old files? If yes,
      that part waits for 2.0.0.

## Earlier ideas (not scheduled)

### Photo converter
- Convert images between formats (jpg, png, webp, bmp, tiff and so on) from the context menu: "Convert to…".
- A small card asks for the target format, quality (for jpg and webp) and an optional resize; works on a selection.
- Runs through the operation queue (progress, cancel); the originals stay, a name that is taken gets a "copy" suffix.

### Later
- Thumbnails for PDF and video; thumbnails in the list view.

### Zen mode animations
- The sidebar slides in from the left edge, the tabs and the address bar slide down from the top; they fade out when the mouse leaves.
- Follows the animation settings of the Settings card (speed, on/off).
