# Changelog

## 1.4.0 - 2026-12-30

### Added
- Removable drives: flash drives and other removable partitions that are not mounted yet show up in the Drives section of the sidebar. A click mounts the drive (through udisks2) and opens it.
- Safe removal: a drive can be unmounted and powered off from the sidebar and from its context menu.
- Hot plug: a drive appears in the sidebar and disappears from it right after it is plugged in or pulled out, because Ebony listens to the udisks2 signals. The regular check (Settings → General → Navigation → Check for new drives) stays as a fallback.
- System-wide install: `scripts/install.sh --system` installs Ebony into `/usr/local` (binary, desktop file, icon and translations) and asks for root only in this mode. `--uninstall` removes the same files. The default install stays in `~/.local`.

### Fixed
- A drive that is already mounted is no longer shown twice in the sidebar.

## 1.3.0 - 2026-12-27

### Added
- Programs start from the file list: Enter or a double click on an executable runs it. Settings choose what happens (run, ask first, or open as a file); a banner asks for confirmation, and executables have their own icons.
- Vim mode: `r` renames the current item (like F2) and `D` moves the selected items to the trash (like Del). `dd` still cuts.
- A shortcut for the list / grid view (`Ctrl+Shift+G` by default, it can be changed in Settings → Shortcuts). The palette command "Toggle grid/list view" shows it.
- Ctrl + mouse wheel changes the size of the items one step at a time (small, medium, large), in the list and in the grid. A touchpad adds its small moves up to a step. The wheel without Ctrl scrolls as before.
- Files can be dropped on a tag in the sidebar: they get the tag, and nothing is copied or moved. Files that have the tag already are skipped, their other tags stay.

## 1.2.2 - 2026-12-27

### Changed
- Bookmarks: `Ctrl+D` and "Bookmark" in the context menu bookmark the selected folders (or the folder under the cursor, or the open folder when there is none). If all of them are already bookmarks, they are removed.

### Fixed
- Settings: the buttons at the right edge (Vim mode, shortcut reset) no longer touch the scroll bar.

## 1.2.1 - 2026-12-27

### Added
- Settings → Appearance → Sidebar: the sidebar and each of its sections (places, bookmarks, tags, drives, system and trash) can be switched off. The sections appear only while the sidebar is on, and the sidebar and the switches slide and fade when they change.

### Changed
- "Copy to", "Move to" and "Extract to" (also inside an archive) choose the folder in the Ebony picker instead of a system dialog.

### Fixed
- The side buttons of the mouse (back and forward) no longer select a file under the cursor and no longer drag it to another folder.

## 1.2.0 - 2026-12-25

### Added
- Access rights of files (`rwxr-xr-x`): a new setting "Permissions" in Settings → Files shows them in the list (in the Type column, which was hidden before) or in the status line next to the selected file. The properties card always shows them.
- Vim mode: `x` runs the selected executable files from their own folder (it asks first when more than one is selected), and `c` opens the context menu of the current item, where `h j k l` move through the menu.
- Decoration plugins: `play = operation` in `[decoration]` makes the animation run only while the operation queue works (copy, move, delete, archives, image conversion); when it is idle the first frame stays on screen. The default `play = always` keeps the old behaviour.
- Russian, Ukrainian and German translations of the new strings.

### Fixed
- Shortcuts card: the tick of the "Don't show" button has room now and is no longer cut off.

## 1.1.0 - 2026-12-25

### Added
- Colored tags: tags are stored in the `user.xdg.tags` extended attribute, with coloured dots next to files, a Tags submenu in the context menu (apply, new tag, clear tags), and a Tags section in the sidebar. A card creates a tag, a tag can change its colour or be removed from the list, and a click on a tag shows the files that have it.
- Keyboard shortcuts card (the Shortcuts button in the status bar) with the most useful keys; it can be turned off at startup.
- Optional automatic theme: follows the system light or dark scheme and switches between two chosen themes.
- Hot reload of `ebony.conf`: changes in the file apply without a restart.
- Russian, Ukrainian and German translations of all new strings.

### Changed
- Vim mode: highlighting and the key hints in Settings were improved.

## 1.0.1 - 2026-12-23

### Added
- AppImage for x86_64: built in CI on Ubuntu 22.04 with Qt 6.12.0 (needs glibc 2.35 or newer) and attached to the release.

### Changed
- The permissions of a plugin are asked in a card inside the window (like the password card), not in a window of its own.

### Fixed
- Message boxes (plugin dialogs, Vim help) were black on glass themes: they get solid colors of the theme now.

## 1.0.0 - 2026-12-21

First stable release.

### Added
- File chooser for other programs: an `xdg-desktop-portal` backend (OpenFile, SaveFile, SaveFiles) and `scripts/file-chooser.sh on|off`.
- `org.freedesktop.FileManager1` D-Bus service ("show in folder" from other applications).
- Vim mode (off by default, `Ctrl+Home`): counts, `gg`/`G`, `yy`, `dd`, `p`, marks and visual selection.
- Settings card with keyboard navigation, shortcut editor, font and icon pickers, interface language (English, Russian, Ukrainian, German).
- Plugin services and events (sandboxed with bubblewrap, JSON-lines protocol), see `docs/PLUGINS.md`.
- Image converter ("Convert to...") as a job of the operation queue; keeps EXIF with `exiftool`.
- Thumbnails of pictures in the icon view; icon size and list column options; icon styles Mono and Dots; system icon themes.
- Themes: theme cards with preview and author, Nothing and Aero Glass example themes (created in `~/.config/ebony/themes` on the first launch).
- Native background blur through `ext-background-effect-v1` and a translucent window for glass themes.
- Zen mode (`Ctrl+.`) with sliding panels and an option to turn the animation off.
- Sort order remembered per folder; mouse Back / Forward buttons; animated cards, banner and command palette.
- Context menu on the path bar: open a folder of the path in a new tab or in the other pane.
- Files open in the registered default application; the choice made in "Open with" is remembered.

### Changed
- D-Bus service files get the install path from CMake, so the same sources install into `~/.local` or `/usr`.

### Known issues
- Background blur needs a compositor that supports `ext-background-effect-v1`; it has not been confirmed on every compositor (Niri).
- The build uses private Qt headers (blur), so the program must be rebuilt after a Qt update.
