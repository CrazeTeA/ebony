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
      otherwise this is a 2.0.0 change. Current plugins run external programs in bubblewrap; Luau runs
      inside Ebony, so the safety comes from our own checks. Plan, in this order:
  - [ ] Branch `feature/luau`. `loadManifest` accepts a new `type = script` (`[script] main = main.luau`) and
        rejects unknown types without crashing. Old plugins are not touched.
  - [ ] Luau pinned to a fixed version (0.751 at the time of writing) through CMake `FetchContent`; only
        `Luau.Compiler` and `Luau.VM` are needed. The pin is updated together with Ebony after a check.
        The user can replace it at build time: `-DEBONY_LUAU_TAG=<tag>` (another release or a nightly) or
        `-DEBONY_LUAU_SOURCE_DIR=<path>`. A non-default version prints a warning: no stability guarantee.
        Luau is linked into Ebony, so a version change means a rebuild. Check `install.sh` and `packaging/`.
  - [ ] A wrapper around the VM: `luaL_sandbox` on the global state and `luaL_sandboxthread` for every script;
        no `io`, `os` or `require` of files. Ebony compiles `.luau` source itself and never loads ready-made
        bytecode. A time limit through the `interrupt` callback, a memory limit through a custom allocator,
        the script runs outside the UI thread and its calls into the window go through a queue.
  - [ ] Permissions like in a browser or on a phone: nothing is allowed until the user allows it. Each
        permission is set apart (read the selection, read the folder, write, notify, navigate) as ask / allow /
        deny, can be changed or revoked at any time on the plugin card in Settings, and is checked in every
        API function, not only when the plugin is enabled. No network access in the first version. If an
        update of a plugin asks for other permissions, it is switched off until approved again (extend
        `signature()`).
  - [ ] API: `notify`, `navigate`, `context`, the same names and meaning as in protocol 1. Commands
        (`[command.*]`) for scripts, with the same `menu`, `when`, `palette`, `key`, `timeout` fields as `action`.
  - [ ] Second step: events for scripts (`folder.changed`, `selection.changed`, `operation.finished`,
        `theme.changed`) with their own approval.
  - [ ] Example `example-luau`, a section in `docs/PLUGINS.md`, translations of the new texts, a line in CHANGELOG.
  - [ ] Open: the Luau sandbox is not formally proven, so keep the permission checks in our API strict and
        add tests for denied calls, a runaway loop and memory use.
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
