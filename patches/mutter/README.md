# mutter: 51.0-3+gp1 and the mobile shell's mutter-mobile 51.1.mobile.22

Nine patches to mutter 51, for a phone. The first five do nothing on a desktop; 0006 fixes a desktop's window too
(one maximized when it went fullscreen and the monitors changed before it came out), 0007 a crash any Wayland
client could cause on any mutter, 0008 a critical any Wayland client asking for fullscreen before its first
commit causes beside another window, and 0009 a crash 0005 brought in when an app closes its window.

| Patch | What it does |
| --- | --- |
| `0001-clutter-blur-keep-the-blur-s-buffers-for-the-next-frame.patch` | clutter: the blur keeps its buffers for the next frame instead of making new ones for every frame it changes in |
| `0002-monitor-manager-let-the-compositor-keep-the-outputs-on.patch` | monitor manager: the compositor can keep the outputs on (`power-save-blocked`), for the always-on display |
| `0003-monitor-allow-a-phone-s-logical-size.patch` | monitor: a phone's logical size is allowed (a 1080x2280 panel at scale 3) |
| `0004-orientation-manager-export-the-tracking-inhibit.patch` | orientation manager: `meta_orientation_manager_inhibit_tracking()` and `_uninhibit_tracking()` exported (META_EXPORT) |
| `0005-window-actor-wayland-sync-again-when-a-surface-changes-size.patch` | window actor (Wayland): a fullscreen window syncs again when its surface changes size |
| `0006-window-a-maximized-window-leaving-fullscreen-fits-the-work-area-as-it-is-now.patch` | window: a maximized (or tiled) window leaving fullscreen is constrained, so it fits the work area as it is now, not as it was when it went fullscreen: the Video Player turned sideways (full screen) and upright again kept its landscape width on the portrait screen |
| `0007-wayland-a-toplevel-tag-for-a-toplevel-without-a-window-is-ignored.patch` | xdg-toplevel-tag (Wayland): a tag set on a toplevel that has no window just now (a modal dialog unmanaged with its parent) is ignored, as every xdg_toplevel request already does, instead of crashing the compositor and the session |
| `0008-window-a-window-not-shown-yet-is-not-raised-as-it-goes-fullscreen.patch` | window: a window not shown yet (a Wayland client asking for fullscreen before its first commit) is not raised as it goes fullscreen: it is in no stack yet (no `meta_window_set_stack_position_no_sync` critical). Not shipped: in no build yet, and none is made for it alone; it rides the next `/opt/gnome-mobile` build made for another reason, with that build's phone boot check |
| `0009-window-actor-wayland-don-t-sync-a-window-actor-that-is-torn-down.patch` | window actor (Wayland): 0005's sync is skipped once the window actor is destroyed; before, GNOME Shell crashed when an app closed its window (`image/test/mutter-close-test.sh`) |

`series` lists them in order. The build scripts take `0*.patch` from this folder in name order.

0006 to 0009 are in neither build below yet. The next `/opt/gnome-mobile` takes them as they are (0006 and
0008 apply 159 lines further down; 0007's file is the same in both mutters). A Debian mutter build with them needs a version after
51.0-3+gp1: [`image/build-mutter.sh`](../../image/build-mutter.sh) still names its build that, though its changelog
line now lists 0001-0009.

The phones' shell crashes for want of 0009. On 12-19 a Mi Pad 5 with 1:0.2.5 crashed (SIGSEGV at address 0x18)
as LibreOffice Writer closed, with the stack 0009 names: `meta_window_get_display` <- `surface_size_changed` <- ... <-
`meta_shaped_texture_set_texture` <- `meta_surface_actor_wayland_dispose` <- ... <- `surface_container_dispose`.
The shipped `surface_size_changed` (offset 0x1b9ce0 in its libmutter) asks for the display with no check, and the
crash's return address is the instruction after that call. On the desk, mutter-mobile with 0001-0008 under gdb
crashes the same way when a window that keeps its buffer is torn down: mousepad's (GTK 3) closed by the shell or its
client killed, and LibreOffice's first window as it starts. With 0009 none of them does. A surface with a
viewport destination size (GTK 4 sets one at a fractional scale) keeps its size as its buffer goes (`update_size`), so
the handler is not called for it.

Each build lists the patches it applied, one file name a line, beside its library: `/opt/gnome-mobile/share/vibeos/mutter-patches`
([`image/build-mobile.sh`](../../image/build-mobile.sh)) and `/usr/share/vibeos/mutter-patches` in `libmutter-51-0`
([`image/build-mutter.sh`](../../image/build-mutter.sh)), both from the build's own record of what applied
([`image/mutter-patches-marker.sh`](../../image/mutter-patches-marker.sh); `image/test/mutter-patches-marker-test.sh`
checks it on the desk). The shell's extension follows Android apps' orientation tags only when the list beside the
libmutter it runs on has 0007: a mutter without 0007 is crashed by a tag on a toplevel without a window, and the two
builds below have no list, so they have no tags.

## Builds that carry them

**mutter 51.0-3+gp1** (`libmutter-51-0`, `gir1.2-mutter-51`, `mutter-common`, `mutter-common-bin`), in the
VibeOS apt archive (component `mutter`, with its source package) and in the system image (0.1.4.3 and later):
Debian's `mutter` 51.0-3 (`mutter_51.0-3.dsc`, sha256
`c8277b85d7cd80f11c9c47fe804573a248fb5e60e7dd888f37a31d5b9ad22759`) with these five after Debian's own series, and
the two symbols 0004 exports added to `debian/libmutter-51-0.symbols`. The archive's 51.0-3+gp1 source package
carries these patches in its `debian/patches/` under the project's former directory name;
[`image/build-mutter.sh`](../../image/build-mutter.sh) now puts them in `debian/patches/vibeos/`, so a rebuild has
the same patches and code but is not byte-identical to the archive's source package. To rebuild it:

    sudo image/build-mutter.sh OUTDIR       # Debian's mutter 51.0-3 + patches/mutter = 51.0-3+gp1

**mutter-mobile 51.1.mobile.22** in `/opt/gnome-mobile` (`lib/libmutter-51.so.0`, `lib/mutter-51/`), the
compositor of the phones' GNOME Shell mobile: the mobile shell project's
[mutter-mobile](https://gitlab.gnome.org/World/MobileShell/mutter-mobile) at tag 51.1.mobile.22 (commit
7e7b25f68c7719ebf3b651808824e0c8bd33020d). The system image's first copy was built on a phone on 5-7 November 2026
with 0001, 0002, 0003 and 0005. The one the phones run in 1:0.2.5, in `vibeos-mobile-shell` 51.1.mobile.22-1+vibeos1
(from `gnome-mobile-20261117-0005.tar`), has 0001-0005: its `lib/libmutter-51.so.0.0.0` (build-id
`0ddb0c84abd74166f8727b9ee8be6d4090757230`) exports 0004's two functions. It was built in the arm64 build chroot
with gcc 16.2.0-4 and is ninja's output as it is (the build directory's RPATH, its symbols kept).
[`image/build-mobile.sh`](../../image/build-mobile.sh) builds `/opt/gnome-mobile` from the tag with all nine:

    sudo image/build-mobile.sh OUT.tar      # mutter-mobile + gnome-shell-mobile 51.1.mobile.22 + patches

## Licence

GPL-2.0-or-later, as mutter.

## How this set was checked

- 51.0-3+gp1: the archive's source package carries these five (in its patch directory under the project's former
  name), byte-identical except 0004, whose description now says "vibeos" where the built copy had the project's
  former name (the code is the same). Debian's 51.0-3 with that series is file for file the build's tree, and the
  system image's `libmutter-51.so.0.0.0` matches the .deb the build's `.changes` lists.
- mutter-mobile in `/opt/gnome-mobile`: the build tree no longer exists. The shipped libraries carry the strings
  0001 and 0002 add, and their build times follow the commits of 0001-0003 and 0005 in this repository.
