# Ebony

A keyboard-first file manager for Linux, written in C++20 with Qt 6.

Ebony is built around a few ideas: everything is reachable from the keyboard (a command palette, optional Vim keys,
sensible shortcuts), file operations never block the window, and the look is yours to change (themes and plugins).

[![Release](https://img.shields.io/github/v/release/CrazeTeA/ebony)](https://github.com/CrazeTeA/ebony/releases/latest)

The interface is available in English, Russian, Ukrainian and German.

## Features

- **Panes and tabs.** Single or dual pane (`Ctrl+\`), tabs per pane, back / forward history, breadcrumb path bar you can edit (`Ctrl+L`).
- **Sidebar.** Places, bookmarks (`Ctrl+D`), tags and drives. Removable drives (flash drives) show up before they are mounted: a click mounts one, and it can be unmounted and powered off safely from the sidebar or its context menu. Drives appear and disappear right after they are plugged in or pulled out. Every section can be switched off in Settings → Appearance, and the sidebar slides in and out.
- **List and grid views**, per-folder sort order, rubber-band selection, drag and drop (copy by default, `Shift` moves, `Ctrl+Shift` links).
- **Command palette** (`Ctrl+K`) with fuzzy search over every command, recent folders, themes and plugin commands.
- **Vim mode** (off by default, toggle with `Ctrl+Home`): `h j k l`, `gg`, `G`, counts like `5j`, `yy`, `dd`, `p`, `v`, `c` (context menu), `x` (run executables), `r` (rename), `D` (move to trash), `q` (quit), `Space`; press `?` in the list for help.
- **Fast search** in the current folder (`Ctrl+F` or `/`) with a live index and highlighted matches.
- **Operations queue** for copy, move, delete and restore: progress, pause, cancel, and a conflict dialog (Replace / Skip / Keep both, optionally for all).
- **Trash** with restore and permanent delete; the confirmation before moving to the trash can be switched off.
- **Archives.** Browse archives like folders, extract here or to a folder, compress to the formats whose tools are installed. Zip and 7z can be password protected (AES-256), and Ebony asks for the password when an archive needs one.
- **Preview panel** with syntax highlighting for code and, if Qt PDF is available, PDF preview.
- **Git marks.** Changed, new, added and deleted files get a mark, folders that contain changes are marked too, and the branch name is shown next to the path.
- **Tags.** Colored tags stored in the `user.xdg.tags` attribute (other file managers can read them): coloured dots next to files, a Tags submenu in the context menu (apply, new tag, clear tags), and a Tags section in the sidebar where you create a tag, change its colour or remove it from the list. A click on a tag shows the files that have it.
- **Open with**, terminal in the current folder (`F4`), properties card (`Ctrl+I`).
- **Refresh** (`F5`) reads the open folder again: a normal folder, an archive or a tag.
- **Themes.** Built-in Ebony (dark) and Ivory (light), your own `*.ebtheme` files with live reload. Optionally Ebony follows the system light or dark scheme and switches between two themes you choose. See [docs/THEMES.md](docs/THEMES.md).
- **Permissions.** Optional access rights (`rwxr-xr-x`) of a file in the list or in the status line (Settings → Files → Permissions); the properties card always shows them.
- **Plugins.** Decorations (which can move only while a file operation runs) and sandboxed actions and services (bubblewrap). See [docs/PLUGINS.md](docs/PLUGINS.md).
- **Settings card** (`Ctrl+,`): language, animations, Vim mode, hidden files, date format, git marks, terminal, confirmations and more. Every option has a reset. Edits to `ebony.conf` are applied without a restart.
- **Animations** for cards, the banner, the command palette and theme changes, with speed and style options. They can be switched off completely.
- **Desktop integration.** Single running window that other programs hand folders to, the `org.freedesktop.FileManager1` D-Bus service ("show in folder" from other apps) and a file chooser backend for `xdg-desktop-portal`.

## Installation

### Requirements

Build:

- A C++20 compiler (GCC or Clang), CMake 3.25 or newer and Ninja.
- Qt 6.4 or newer with the modules Core, Gui, Widgets, Concurrent, Network, DBus and the Linguist tools (`lrelease`, `lupdate`).
- Qt PDF is optional: without it the PDF preview is disabled.
- CMake downloads Luau (a library for plugin scripts, still in development) at the first configure, so `git` and a network connection are needed once. Without a network, point `-DEBONY_LUAU_SOURCE_DIR=<path>` to a Luau source folder.

Runtime (all optional):

- `git`, for the git marks.
- `bubblewrap` (`bwrap`), for plugin actions and services.
- `udisks2`, for removable drives (mount, safe removal, hot plug).
- Archive tools of your distribution (for example `zip`, `7z`, `tar`, `xz`): Ebony offers only the formats whose tools it finds.

On Arch Linux:

```bash
sudo pacman -S --needed base-devel cmake ninja qt6-base qt6-tools git bubblewrap
```

Other distributions name the packages differently; install the Qt 6 development packages together with the Qt 6 tools package.

### Build and install

```bash
git clone https://github.com/CrazeTeA/ebony.git
cd ebony
scripts/install.sh
```

The script builds the release version in `build-release/` and installs it into `~/.local` (no `sudo`): the binary,
the launcher entry, the icon, the D-Bus services and the portal file. Make sure `~/.local/bin` is in your `PATH`
if you want to start it from a terminal; the launcher entry points to the binary directly.

To make Ebony the default file manager for folders:

```bash
scripts/install.sh --default
```

The script prints the previous default, so you can go back with `xdg-mime default <previous>.desktop inode/directory`.

### System-wide install

```bash
scripts/install.sh --system
```

This installs Ebony into `/usr/local` (the binary, the launcher entry, the icon and the translations) for all users. Root (`sudo` or `pkexec`) is asked only for this mode; the default install stays in `~/.local`.

### Arch Linux

```bash
git clone https://github.com/CrazeTeA/ebony.git
cd ebony/packaging/arch
makepkg -si
```

This builds a package from the latest release and installs it into `/usr`.

### AppImage

Download `Ebony-<version>-x86_64.AppImage` from the [Releases](https://github.com/CrazeTeA/ebony/releases) page, make it executable and run it:

```bash
chmod +x Ebony-*-x86_64.AppImage
./Ebony-*-x86_64.AppImage
```

It is built on Ubuntu 22.04 and needs glibc 2.35 or newer. To update, download the new file and replace the old one.

### Updating

Close Ebony first (a running window keeps the D-Bus name), then:

- **Built with `scripts/install.sh`:** `git pull --tags` in the cloned folder, then `scripts/install.sh` again. Your settings in `~/.config/ebony` stay.
- **Arch Linux package:** `git pull` in the cloned folder, then `cd packaging/arch && makepkg -si`.
- **AppImage:** download the new file from Releases.

### Build by hand

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/ebony
```

To install from your own build directory: `cmake --build build --target install` (the prefix is `~/.local` unless you set `CMAKE_INSTALL_PREFIX`).

### Uninstall

```bash
scripts/install.sh --uninstall            # installed into ~/.local
scripts/install.sh --system --uninstall   # installed with --system
```

Your settings in `~/.config/ebony` are not removed.

## Usage

```text
ebony [options] [path...]

  -n, --new-instance   do not reuse a running Ebony; open a separate window
      --portal-backend started by the desktop portal: no window, only the file chooser
  -h, --help           help
  -v, --version        version
```

Several paths open in tabs. If Ebony is already running, a second launch hands its paths to the running window
(switch this off in Settings, General, "Reuse the running window").

### Shortcuts

All of them can be changed in the `[keys]` section of the config file.

| Action | Shortcut |
|---|---|
| Command palette | `Ctrl+K` |
| Settings | `Ctrl+,` |
| Keyboard shortcuts card | the Shortcuts button in the status bar |
| Vim mode on / off | `Ctrl+Home` |
| Dual pane / switch pane | `Ctrl+\` / `Tab` |
| Sidebar / focus the sidebar | `Ctrl+B` / `Ctrl+Shift+B` |
| Bookmark this folder | `Ctrl+D` |
| Next theme | `Ctrl+Shift+L` |
| Parent folder | `Ctrl+Up` |
| Back / forward | `Shift+Left` / `Shift+Right` |
| New / close / reopen tab | `Ctrl+T` / `Ctrl+W` / `Ctrl+Shift+T` |
| Next / previous tab | `Ctrl+Tab` / `Ctrl+Shift+Tab` (or `Ctrl+PgDown` / `Ctrl+PgUp`) |
| Go to tab 1-9 | `Ctrl+Shift+1` ... `Ctrl+Shift+9` |
| Search in the folder | `Ctrl+F` or `/` |
| Edit the path | `Ctrl+L` |
| New file / new folder | `Ctrl+N` / `Ctrl+Shift+N` |
| Cut / copy / paste | `Ctrl+X` / `Ctrl+C` / `Ctrl+V` |
| Rename | `F2` |
| Terminal here | `F4` |
| Refresh the folder | `F5` |
| Properties | `Ctrl+I` |
| Move to trash / delete permanently | `Del` / `Shift+Del` |

The defaults avoid the usual tiling window manager bindings (Alt+arrows, Ctrl+digits).

### Files and folders

| Path | What |
|---|---|
| `~/.config/ebony/ebony.conf` | Settings, shortcuts (`[keys]`), terminal command |
| `~/.config/ebony/themes/` | Your themes (`*.ebtheme`) |
| `~/.config/ebony/plugins/` | Your plugins |

### Troubleshooting

- **Slow start.** `EBONY_TRACE_STARTUP=1 ebony --new-instance` prints a timeline of the start (the time before `main()`, the theme, the window) so you can see where the time goes.
- **Slow folder.** `EBONY_TRACE_NAV=1 ebony` prints how long opening a folder takes and when the window stops responding.
- **Plugins do not run.** Install `bubblewrap`. On some systems (for example Ubuntu 24.04 and newer) the sandbox needs extra settings for user namespaces; see [docs/PLUGINS.md](docs/PLUGINS.md).
- **No PDF preview.** Ebony was built without the Qt PDF module.

## Development

```text
src/            application sources
data/           desktop entry, icon, D-Bus services, portal file
docs/           THEMES.md, PLUGINS.md
scripts/        install.sh
tools/          searchbench: benchmark of the search engine
translations/   Qt Linguist files (ebony_ru.ts, ebony_uk.ts, ebony_de.ts)
```

Build with Clang-Tidy: `cmake -S . -B build -G Ninja -DEBONY_CLANG_TIDY=ON`.

Search benchmark: `cmake --build build-release --target searchbench`.

### Translations

English is the source language. The strings live in the code as `tr("...")`; the translation files are in `translations/`
and are compiled into the program at build time.

```bash
# update the .ts files after changing strings in the code
/usr/lib/qt6/bin/lupdate src -no-obsolete -ts translations/ebony_ru.ts translations/ebony_uk.ts translations/ebony_de.ts
```

Open a `.ts` file in Qt Linguist or edit it by hand. To add a language, create `translations/ebony_<code>.ts` with `lupdate`,
list it in `CMakeLists.txt` and add the language to the "Interface language" option in `src/Settings.cpp`.

## License

Ebony is free software: you can redistribute it and modify it under the terms of the
GNU General Public License, version 3 or (at your option) any later version.
See [LICENSE](LICENSE).

## Contributing

Issues and pull requests are welcome. Please describe what you changed and how you checked it.
