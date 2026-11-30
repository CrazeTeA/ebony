# Ebony plugins

A plugin is a folder in `~/.config/ebony/plugins/` with a `plugin.ini`. Plugins are off until you turn them on:
open the command palette (`Ctrl+K`) and run **Plugin: <name>** (it toggles; the hint shows `on` / `off` /
`error`). **Plugins: reload** rescans the folder, **Plugins: open folder** opens it. The list of enabled plugins
is remembered.

On first launch the folder gets `example-dot`: copy it to start your own.

## Plugin types

| `type` | What it is | Runs code? |
|---|---|---|
| `decoration` | A picture or an animation in a corner of the window | No |

More types (with code, in a sandbox) are planned.

## `plugin.ini`

```ini
[plugin]
id          = dancing-cat      ; optional: a-z, 0-9, dot, dash, underscore (default: the folder name)
name        = Dancing Cat
version     = 1.0
author      = You
type        = decoration
description = A cat that dances in the corner.

[decoration]
image   = cat.png              ; a sprite sheet inside the plugin folder
frames  = 8                    ; 1-512
columns = 4                    ; frames per row; 0 = all in one row
fps     = 10                   ; 1-30
size    = 96                   ; height on the screen, px (16-400); the width keeps the proportions
corner  = bottom-right         ; top-left | top-right | bottom-left | bottom-right
margin  = 12                   ; px from the edge (0-200)
opacity = 1.0                  ; 0.05-1
```

## The sprite sheet

All frames are the same size and lie in a grid, from left to right and from top to bottom. With `frames = 8` and
`columns = 4` the picture is two rows of four frames. PNG or WebP with transparency is the best choice.

## Limits and safety

- A decoration does not run any code. The mouse passes through it.
- The picture must be inside the plugin folder (no absolute paths, no `..`, no links out of the folder),
  png, webp or jpg, at most 16 MB and 8192 px on a side.
- A plugin with a mistake is shown in the palette with the hint `error`; selecting it shows the reason.
- Install plugins only from sources you trust: the picture is decoded by Qt's image readers.