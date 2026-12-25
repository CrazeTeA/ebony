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
play    = always               ; always | operation: move only while files are copied, moved or deleted
```

All frames are the same size and lie in a grid, from left to right and from top to bottom. With `play = operation` the first frame is the resting pose: the animation runs only while the operation queue
works (copy, move, delete, archives, image conversion) and stops on that frame when it is idle. A decoration runs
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

## Services and events (type `action`)

An action plugin can also run a **service**: a program that starts when the plugin is enabled, stays in the
background in the sandbox and talks to Ebony in JSON lines (one JSON object per line) on stdin and stdout.

```ini
[service]
run    = python3 {plugin}/service.py   ; {plugin} = the plugin folder (it works in command lines too)
events = folder.changed, selection.changed, operation.finished, theme.changed
api    = notify, navigate, context
```

The service sees only its own folder (read-only) and an empty `/tmp`; the network follows
`[permissions] network`. When you enable the plugin Ebony shows the events it receives and the methods it may
call; if an update asks for more, the plugin is switched off until you approve it again.

### Protocol 1

Ebony to the plugin:

```json
{"type":"hello","protocol":1,"app":"ebony","version":"0.7.0","plugin":"id","events":[...],"api":[...]}
{"type":"event","event":"folder.changed","data":{"path":"/home/me/Downloads"}}
{"type":"event","event":"selection.changed","data":{"paths":["..."],"count":3,"folder":"..."}}
{"type":"event","event":"operation.finished","data":{"ok":true,"summary":"Copied 3 items"}}
{"type":"event","event":"theme.changed","data":{"name":"Nothing"}}
{"type":"response","id":1,"ok":true,"result":...}
{"type":"shutdown"}
```

`selection.changed` is sent at most every 150 ms and only when the selection really changed; `paths` holds
at most 200 items (`count` is the real number). With nothing selected it holds the current item.

The plugin to Ebony (every request gets a `response` with the same `id`):

```json
{"type":"request","id":1,"method":"notify","params":{"text":"Hello","ms":3000}}
{"type":"request","id":2,"method":"navigate","params":{"path":"/home/me"}}
{"type":"request","id":3,"method":"context"}
```

| Method | What it does | Result |
|---|---|---|
| `notify` | A banner "<plugin name>: <text>" (500 characters, 0.5 to 30 s) | `true` |
| `navigate` | Opens an existing absolute folder in the active pane | `true` |
| `context` | The current folder and up to 200 selected paths | `{"folder": ..., "selection": [...]}` |

A method you did not list in `api` is answered with an error. Limits: at most 30 requests per second, a line
at most 1 MB, at most 3 restarts per minute after a crash (then the service is switched off). Lines that are
not JSON objects are ignored; what the service writes to stderr is not shown.
`example-events` is a small service in Python.


## Safety

- A decoration runs no code. Its picture must be inside the plugin folder (no absolute paths, no `..`, no links
  out of it), png, webp or jpg, at most 16 MB and 8192 px on a side.
- A plugin with a mistake is shown in the palette with the hint `error`; selecting it shows the reason.
- Install plugins only from sources you trust.