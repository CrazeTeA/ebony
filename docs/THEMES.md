# Ebony themes

A theme is a single text file named `*.ebtheme`. Put it into `~/.config/ebony/themes/`: Ebony picks the
file up automatically and re-applies it as soon as you save it, no restart needed. Switch themes with
`Ctrl+Shift+L` (the `toggleTheme` action in `[keys]`), by clicking the theme name in the bottom-right
corner, or from the command palette (`Ctrl+K`, "Theme: ..."). The chosen theme is remembered.

Built-in themes: **Ebony** (dark) and **Ivory** (light). On first launch the themes folder gets a ready
theme, `Nothing.ebtheme` (black, white and red): it lists every key, so use it as a template.

## Minimal theme

Every key is optional. Anything you leave out is taken from the base theme (`base`).

```ini
[meta]
name = My Theme
| `base` | `ebony` or `ivory`: where to take everything you did not set. |

[colors]
accent = #FF9E64
```

## File format

- Sections look like `[section]`, entries like `key = value`. Keys are case-insensitive.
- Comments: a line starting with `#` or `;`, or the tail of a line after whitespace and `#`.
- Colors: `#RRGGBB`, `#AARRGGBB` (with transparency, see `[widget.window]`) or a Qt color name (`red`, `tomato`, ...).
- The `[qss]` section is the exception: everything up to the next section is read verbatim
  (use normal `/* ... */` comments there).

### `[meta]`

| Key | Value |
|---|---|
| `name` | Theme name. Shown in the corner and used for selection. Must be unique. |
| `author` | Author (optional). |
| `base` | `ebony`, `ivory` or `nothing`: where to take everything you did not set. |
| `dark` | `true` (default) for dark code highlighting, `false` for light. |

### `[colors]`

| Key | What it paints |
|---|---|
| `bg` | Window background. |
| `surface` | Panel background (files, preview, sidebar). |
| `elevated` | Raised or highlighted things: menus, input fields, the selected row, cards. |
| `border` | Borders and separators. |
| `text` | Main text. Also the color of the close cross. |
| `textDim` | Secondary text (sizes, dates, captions). |
| `accent` | Accent: active panel, selection, folders, progress, the rubber-band selection, the close cross on hover. |

### `[metrics]`

| Key | Range | Effect |
|---|---|---|
| `radius` | 0-24 | Corner radius of panels. `0` gives sharp corners. |
| `radiusSmall` | 0-24 | Corner radius of rows, inputs and buttons. |
| `rowHeight` | 22-48 | Height of a file list row. |

### `[fonts]`

| Key | Effect |
|---|---|
| `ui` | Interface fonts, comma-separated in order of preference, e.g. `Space Mono, JetBrains Mono, monospace`. The first installed family is used. |
| `display` | Font for large labels (percentages, titles). |
| `size` | Interface font size in pixels (9-20). |

### `[syntax]`

Colors of code highlighting in the preview: `keyword`, `type`, `string`, `number`, `comment`, `function`,
`preproc`, `heading`, `variable`. Anything you leave out comes from the base theme.

### `[widget.<name>]`: parameters of custom-drawn widgets

Part of the interface is drawn by Ebony itself (the copy progress bar, list rows, icons, close crosses).
Their look is chosen with parameters. Every parameter has a default (the "standard widget"): a theme only
lists what it wants to change.

| Section | Parameter | Values | Status |
|---|---|---|---|
| `[widget.reveal]` | `style` | `circle`, `dots`, `wipe` | works |
| `[widget.close]` | `style` | `cross`, `dots` | works |
| `[widget.progress]` | `shape` | `bar`, `dots` | parsed; the widget will use it in an upcoming update |
| `[widget.progress]` | `dotSize`, `dotGap` | number, px | same |
| `[widget.row]` | `selection` | `bar`, `fill`, `dot` | same |
| `[widget.row]` | `hover` | `fill`, `outline` | same |
| `[widget.icons]` | `style` | `color`, `mono`, `dots` (a dot matrix) | works |
| `[widget.window]` | `translucent` | `true`, `false` | works: marks a glass theme. The window itself is always translucent, so colors with alpha (`#AARRGGBB`) show what is behind it; this key turns the blur request on. `docs/examples/AeroGlass.ebtheme` is an example |
| `[widget.window]` | `blur` | `true`, `false` | works, only with `translucent = true`: `true` (the default) asks the compositor to blur what is behind the window (`ext-background-effect-v1`); `false` leaves the blur to the compositor's own rules, see `docs/GLASS.md` |

`[widget.close]` is the cross of the tabs and of the cards (for example, the file properties card). By
default it follows `[widget.progress] shape`: a theme with dotted progress (Nothing) gets a cross made of
dots, every other theme gets a plain cross. Set `style` to choose explicitly.

Color values in parameters may use theme tokens: `bg`, `surface`, `elevated`, `border`, `text`, `textDim`,
`accent`.

### `[qss]`: style of ordinary widgets

Everything Qt paints itself (buttons, inputs, column headers, scroll bars, tooltips, the status bar) can be
overridden with a regular Qt Style Sheet. It is appended after the built-in style, so at equal specificity
your rule wins.

Available variables:

`@bg` `@surface` `@elevated` `@border` `@text` `@textDim` `@accent` `@radius` `@radiusSmall` `@rowHeight` `@fontSize`

```ini
[qss]
/* Accent border on the active panel and crisp column headers */
QFrame#Surface[active="true"] { border:1px solid @accent; }
QHeaderView::section { border-bottom:1px solid @border; color:@text; }
QToolTip { border-radius:0; }
```

Object names (`objectName`) of the key widgets, for selectors like `QFrame#Surface`:

| Name | Widget |
|---|---|
| `Surface` | A file panel (the active one has the property `active="true"`). |
| `Preview` | The preview panel. |
| `Sidebar` | The sidebar. |
| `Overlay` | Floating cards: command palette, banner, operations queue, file properties. |
| `BannerAccept` | The confirm button in the banner. |
| `ThemeChip` | The theme name in the bottom-right corner. |
| `PreviewMessage`, `PreviewCaption` | Messages and caption in the preview. |

## Examples

### A variant of the Nothing example

```ini
[meta]
name = Nothing Soft
base = ebony

[colors]
bg       = #000000
surface  = #000000
accent   = #FF3B30          ; a slightly lighter red

[metrics]
radius = 0

[widget.progress]
shape = dots

[widget.reveal]
style = wipe                ; a wipe instead of dots
```

### A light theme based on Ivory

```ini
[meta]
name = Paper
base = ivory

[colors]
bg      = #FAF7F0
surface = #FFFFFF
accent  = #C2410C
```

### A dark theme with dotted close crosses

```ini
[meta]
name = Dotted
base = ebony

[widget.close]
style = dots
```

## How it works

1. Theme files are read at startup and whenever the themes folder changes.
2. Missing values are taken from the base theme.
3. When a theme is applied, colors, metrics, fonts, the palette, code highlighting and the window style
   (built-in QSS plus your `[qss]`) are updated; widgets that carry their own style sheets are recolored
   automatically.
4. `[widget.*]` parameters are read by custom-drawn widgets when they paint. Those widgets know nothing
   about theme names.

## Limitations

- Context menus still carry their own style, so `[qss]` does not affect them yet (they will move to the
  shared style later).
- Parameters marked "parsed" in the table are already read, but the widgets will start honoring them as
  updates land.
- Duplicate theme names are ignored: the built-in one wins, otherwise the file that comes first
  alphabetically.
- Mistakes in a file (such as an invalid color) are printed to the terminal; the theme is applied with
  everything that could be read.
