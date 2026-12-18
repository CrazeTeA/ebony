# Glass themes and compositors

A theme such as AeroGlass.ebtheme makes the window translucent ([widget.window] translucent = true).
The blur behind it is made by the compositor, so it is set up per compositor.
Find the app id of the window first: hyprctl clients (class), niri msg windows (App ID).
Below the app id is written as ebony; use what your compositor shows.

Without blur behind the window (GNOME without extensions, COSMIC without Frosted Glass) the panels are simply
see-through, and the text can be hard to read on a busy wallpaper.

## Mango

    blur=1
    blur_optimized=1
    blur_params_num_passes=3
    blur_params_radius=8
    blur_params_noise=0.02
    blur_params_saturation=1.3
    border_radius=8

## Hyprland

    decoration {
        rounding = 8
        blur {
            enabled = true
            size = 8
            passes = 3
            noise = 0.02
            ignore_opacity = true
            new_optimizations = true
        }
    }

Newer versions describe rules in a Lua form (hl.window_rule); the decoration.blur options keep their names.
Turn the blur off for one window with the no_blur rule.

## niri (26.04 or newer)

    window-rule {
        match app-id="ebony"
        geometry-corner-radius 8
        clip-to-geometry true
        draw-border-with-background false
        background-effect {
            blur true
        }
    }

Global blur settings go to the blur {} section of the config.

Without draw-border-with-background false the focus ring of niri is drawn as a solid rectangle under the window
and shows through it: the focused window looks plain blue.

## KDE Plasma 6

The window must be translucent (it is) and marked for blur:

- Plasma 6.7 and newer use the ext-background-effect protocol; Ebony does not ask for it yet.
- Older: install a Force Blur effect (Better Blur / kde-blur), enable it in System Settings -> Desktop Effects
  and add the window class ebony in its settings.

## COSMIC (1.3 or newer)

Settings -> Desktop -> Appearance -> Style -> Frosted Glass, then enable it for application windows.

## GNOME

No window blur of its own. The Blur My Shell extension: Applications -> add Ebony and lower its opacity.
