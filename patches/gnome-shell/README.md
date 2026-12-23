# GNOME Shell mobile 51.1.mobile.22

Nine patches to the mobile shell project's [gnome-shell-mobile](https://gitlab.gnome.org/World/MobileShell/gnome-shell-mobile)
at tag 51.1.mobile.22 (commit c602286053f9e06b3493decb4a9dabe8ba20ad9c), the GNOME Shell the phones run from
`/opt/gnome-mobile`.

| Patch | What it does |
| --- | --- |
| `0001-keyboard-stop-waiting-for-the-actor-of-a-window-that.patch` | keyboard: stop waiting for the actor of a window that is gone |
| `0002-blur-effect-blur-at-a-quarter-of-the-resolution-at-least.patch` | blur effect: blur at a quarter of the resolution at least, so a growing blur does not reallocate full-size buffers |
| `0003-keyboard-keep-a-window-moved-for-the-osk-above-it.patch` | keyboard: a window moved for the on-screen keyboard is kept above it while the keyboard is up; the fit takes only the vertical maximize off, so the tiled-left/right states stay and libadwaita draws the tiled look, square corners, over the keys (not the floating one), and the close ORs the vertical bit back in, so the window gets exactly the maximize flags it had (the earlier fit's unmaximize() floated it, the earlier close's maximize() upgraded a window maximized only vertically). Not shipped: the shipped `libshell-51.so` has the earlier 0003; none is built for the rewrite alone, it rides the next `/opt/gnome-mobile` build made for another reason, with that build's phone boot check |
| `0004-layout-let-an-extension-hold-the-stage-hidden-at-startup.patch` | layout: an extension can hold the stage hidden at startup (the splash stays until the lock screen) |
| `0005-screenShield-connect-the-power-save-handler-only-where-mutter-exports-the-mode.patch` | screenShield: the power-save handler is connected only where mutter exports the mode |
| `0006-layout-never-show-the-stage-of-a-locked-startup-on-a-timeout.patch` | layout: a session mode with `lockedStartup` (vibeos) never shows a held stage on a timeout; with no lock screen it shows nothing and ends the session |
| `0007-workspacesView-connect-monitors-changed-before-building-the-views.patch` | workspacesView: the overview's own `monitors-changed` handler runs before its views' backgrounds, so a monitor just gone gets no background made again (no `meta_display_get_monitor_geometry` criticals at the first monitor change). Not shipped: in no build yet, and none is made for it alone; it rides the next `/opt/gnome-mobile` build made for another reason, with that build's phone boot check |
| `0008-screenshot-clear-the-offscreen-before-painting-the-stage.patch` | screenshot: the offscreen a screenshot paints the stage into is cleared first (`CLUTTER_PAINT_FLAG_CLEAR`, Screenshot, ScreenshotArea, PickColor and the screenshot UI), so what nothing paints is transparent in it, not what the buffer's memory held (dotted strips along the shade's edges, where it shrinks the windows behind it). Not shipped: in no build yet, and none is made for it alone; it rides the next `/opt/gnome-mobile` build made for another reason, with that build's phone boot check |
| `0009-overviewControls-lay-out-the-controls-before-a-gesture-reads-their-boxes.patch` | overviewControls: an overview gesture that shows the overview for the first time lays the controls out before it reads their boxes. A startup held with 0004 has no startup animation, so the boxes were missing: the gesture's distance was NaN, every swipe from the bottom edge logged "Invalid position" and threw in `vfunc_allocate()`, and a swipe up and back down left the overview over the app. Not shipped: in no build yet, and none is made for it alone; it rides the next `/opt/gnome-mobile` build made for another reason, with that build's phone boot check |

`series` lists them in order. [`image/build-mobile.sh`](../../image/build-mobile.sh) applies them (`0*.patch`, in
name order) with [`patches/mutter`](../mutter/) to mutter-mobile:

    sudo image/build-mobile.sh OUT.tar      # mutter-mobile + gnome-shell-mobile 51.1.mobile.22 + patches

## Shipped in

`/opt/gnome-mobile` in the VibeOS system image (0.1.4.3 and later): `lib/gnome-shell/libshell-51.so` (the shell's
JavaScript is a GResource inside it) is the tag with 0001, 0002, 0004 and 0005 and the earlier 0003; the rewritten
0003 and 0006-0009 are in no image yet. The shell's other files there (`libst-51.so`, `bin/gnome-shell`, ...)
are built from the tag: none of the nine changes their sources.
The mutter-mobile shipped in the same `/opt/gnome-mobile` was built with [`patches/mutter`](../mutter/) 0001-0003 and
0005; 0004 came later.

`lib/gnome-shell/libshell-51.so.before-osk-top` is a leftover of an earlier build that nothing loads; its source is the
tag with 0001 (with or without 0002).

## Licence

GPL-2.0-or-later, as GNOME Shell.

## How this set was checked

The tree the shipped `libshell-51.so` was built in is the tag with 0001-0005 as 0003 read when that build was made,
except one comment that now says "vibeos" where the built copy had the project's former name. All 162 JavaScript
resources in the shipped library equal that tree's files; the shipped library is byte-identical to the build's
output. 0003 is rewritten since (the shipped library's fit floats a fitted window, the rewrite tiles it); the
rewrite is in no build yet, and the paragraph below tells how it is checked.

The rewritten 0003 is checked by the fit case of [`extension/tests/keyboard-overlay.sh`](../../extension/tests/keyboard-overlay.sh): it runs the stock GNOME Shell 51 (mutter 51) with `keyboard-standin.js` standing in for the patched mobile shell, and reads the maximize flags on `notify::maximized-vertically`, which mutter emits within the `set_unmaximize_flags` call, before the stock shell's input method can close the keys for the window's resize and before the close puts the flags back. With the standin of the earlier 0003 the case fails: the fitted window has no maximize flags left (`saw 0`). With the standin of the rewrite it passes: the window keeps its horizontal maximize (`saw 1`) and grows back when the keys close, and the plain and overlay cases pass with either. The tiled-left/right states that libadwaita draws the tiled look for are the xdg-shell states mutter's edge constraints give a horizontally-maximized window; the look itself, square corners over the keys, is for the phone's display to show.

0006 applies after them with no fuzz. The tag with 0001-0006 and the brightnessManager patch dropped since (below),
built in the same arm64 build chroot (`src/libshell-51.so` only, as `build-mobile.sh` configures it), gave a library
whose 163 resources equal the shipped library's but for `ui/layout.js`, `ui/sessionMode.js` and
`misc/brightnessManager.js`, each the patched file, and 0003's comment in `ui/keyboard.js`; without that patch
`misc/brightnessManager.js` is the tag's, as in the shipped library.
[`extension/tests/lock-fail-closed.sh`](../../extension/tests/lock-fail-closed.sh) passed all its cases with it in
place of the shipped library, in an emulated (qemu-user) shell.

A brightnessManager patch, 0007 until 2026-12-19, is dropped: it saved the brightness of a monitor without EDID (the
phones' DSI panels) and found it again, so a shell start put a saved level back over the backlight before the
extension loads. The extension's `brightness.js` saves no level since (owner, 12-19: only the user and auto brightness
change the brightness). Without the patch the shell's own save at startup throws "Argument string may not be null" for
such a panel and saves nothing, as the shipped library always has. The patches after it moved down one number.

0007 applies after them with no fuzz (on the tag's `js/` with 0001-0006). It has not been built yet: the next
`/opt/gnome-mobile` build carries it, with mutter's 0008. Until then `lock-fail-closed.sh tv` allows the criticals
the two fix, and only from a shell whose mutter list (`PREFIX/share/vibeos/mutter-patches`) has not got mutter's
0008.

0008 applies after them with no fuzz (on the tag's `js/` and `src/` with 0001-0007) and changes
`src/shell-screenshot.c` only, which `libshell-51.so` is built from. It has not been built yet either: the next
`/opt/gnome-mobile` build carries it. The flag is public in mutter-mobile 51.1.mobile.22 (`clutter-paint-context.h`),
and both calls hand their flags to `clutter_stage_paint_to_framebuffer`, which clears the framebuffer with it; mutter's
own screen casts pass it for a frame they paint whole (`meta-stream-source.c`).

0009 applies after them with no fuzz (on the tag's `js/` and `src/` with 0001-0008) and changes `js/ui/overviewControls.js`
only. It has not been built yet either. [`image/test/overview-gesture-test.sh`](../../image/test/overview-gesture-test.sh)
checks it without a build: it runs a headless GNOME Shell Mobile from `/opt/gnome-mobile` whose
`ui/overviewControls.js` is replaced through `G_RESOURCE_OVERLAYS`, once without 0009 and once with it, after a startup
an extension of the test's own held. In an emulated (qemu-user) arm64 shell of 51.1.mobile.22 (2026-12-06), without
0009 a swipe up and back down left the overview shown and the shell logged 59 "Invalid position" lines; with it the app
stayed shown, a swipe up showed the overview, and none were logged.
