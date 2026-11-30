# Ebony plugins

A plugin is a folder in `~/.config/ebony/plugins/` with a `plugin.ini`. Plugins are off until you turn them on:
open the command palette (`Ctrl+K`) and run **Plugin: <name>** (it toggles; the hint shows `on` / `off` /
`error`). **Plugins: reload** rescans the folder, **Plugins: open folder** opens it. The list of enabled plugins
is remembered.

On first launch the folder gets two examples: `example-dot` (a decoration) and `example-checksum` (an action).
Copy one to start your own.

## Plugin types

| `type` | What it is | Runs code? |
|---|---|---|
| `decoration` | A picture or an animation in a corner of the window | No |
| `action` | Menu items, palette commands and shortcuts that run a program | Yes, in a sandbox |

## `[plugin]`

```ini
[plugin]
id          = my-plugin        ; optional: a-z, 0-9, dot, dash, underscore (default: the folder name)
name        = My Plugin
version     = 1.0
author      = You
type        = decoration       ; or action
description = What it does.
```

## Type `decoration`

```ini
[decoration]
image   = cat.png              ; a sprite sheet inside the plugin folder (png, webp, jpg)
frames  = 8                    ; 1-512
columns = 4                    ; frames per row; 0 = all in one row
fps     = 10                   ; 1-30
size    = 96                   ; height on the screen, px (16-400); the width keeps the proportions
corner  = bottom-right         ; top-left | top-right | bottom-left | bottom-right
margin  = 12                   ; px from the edge (0-200)
opacity = 1.0                  ; 0.05-1
```

All frames are the same size and lie in a grid, from left to right and from top to bottom. A decoration runs
no code and the mouse passes through it.

## Type `action`

```ini
[permissions]
fs.read  = selection           ; none | selection | folder
fs.write = none                ; none | selection-folder | folder
network  = false

[command.convert]
title   = Convert to WebP
run     = ./convert.sh {selection}
menu    = selection            ; none | selection | background | both: the context menu
when    = ext:png,jpg          ; file | dir | ext:png,jpg ; empty = anything
palette = true                 ; also in the command palette
output  = none                 ; none | banner: show the last lines the command printed
key     = Ctrl+Alt+W           ; optional shortcut
timeout = 300                  ; seconds, 1-3600
```

- `run` is a program and its arguments. There is no shell: every word is one argument, so file names with
  spaces and quotes are safe. `./name` is a file inside the plugin folder; anything else is a program name
  looked up in the sandbox. For a shell script use `sh ./script.sh {selection}` or make the script executable.
- `{selection}` (a separate word) becomes the selected paths, one argument each. `{folder}` is the current folder.
- `menu = selection` shows the item when files are selected; `background` when you click an empty place in the
  folder. `when` limits the item to certain selections.
- A shortcut that clashes with a built-in one may not work.

### Permissions and the sandbox

Commands run in [bubblewrap](https://github.com/containers/bubblewrap) with a new user, process and network
namespace. The sandbox sees the system (`/usr`, `/etc`) read-only, an empty `/tmp`, the plugin folder read-only
and only what `[permissions]` lists:

| Key | Value | Access |
|---|---|---|
| `fs.read` | `selection` | the selected files and folders |
| `fs.read` | `folder` | the current folder |
| `fs.write` | `selection-folder` | the folders that contain the selected items (read and write) |
| `fs.write` | `folder` | the current folder (read and write) |
| `network` | `true` | network access |

When you enable an action plugin, Ebony shows its commands and permissions and asks. If an update of the plugin
asks for other permissions, it is switched off until you approve it again.

Without `bwrap` an action plugin does not run. On some systems (for example Ubuntu 24.04 and newer) the
sandbox may need extra settings for user namespaces. As a last resort the palette command **Plugins: run without
sandbox** lets plugin commands run with your normal access rights; leave it off unless you trust the plugins.

## Safety

- A decoration runs no code. Its picture must be inside the plugin folder (no absolute paths, no `..`, no links
  out of it), png, webp or jpg, at most 16 MB and 8192 px on a side.
- A plugin with a mistake is shown in the palette with the hint `error`; selecting it shows the reason.
- Install plugins only from sources you trust.