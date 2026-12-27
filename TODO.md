# Ebony: plans

Versions follow semantic versioning: new features raise the second number (1.3.0), fixes the third (1.2.3).
The first number changes only when something that worked before stops working (an old `ebony.conf`,
an old plugin, a key binding that was taken away).

## 1.3.0: keyboard, files, tags

- [ ] Bring `feature/permissions` up to date with `main` and merge it (permissions display settings,
      Vim `x` to run an executable, `c` for the context menu).
- [ ] Vim: `r` renames the current file.
- [ ] Vim: `D` (Shift+D) moves the selection to the trash, so the hand stays off the Delete key.
      Check that it does not clash with `dd`.
- [ ] Run executable files: Enter or double click starts a file that has the execute bit
      (Selena Batcher opens in Kate now). Ask first for files that are not from a known place;
      scripts and AppImages included.
- [ ] Tags: drag a file onto a tag in the sidebar to mark it with that tag.
- [ ] Bindable shortcut for the list / grid switch, Ctrl + mouse wheel changes the size of the items.
- [ ] Release workflow (`appimage.yml`): take the title and the notes of a release from `CHANGELOG.md`
      so that `gh release edit` is not needed.

## 1.4.0: drives

- [ ] Removable drives (flash drives): show them in the sidebar, mount on click, safe removal
      (unmount and power off) from the sidebar and the context menu, through udisks2.
- [ ] Hot plug: a drive appears and disappears without a restart (the 4 s poll can become D-Bus signals).

## 1.5.0: plugins and the cloud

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
