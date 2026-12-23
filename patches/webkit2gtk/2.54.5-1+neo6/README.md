# WebKitGTK 2.54.5-1+neo6

The WebKitGTK 6.0 (GTK 4) for VibeOS: Debian's `webkit2gtk` 2.54.5-1 with eight patches and a changed
`debian/rules`, cross-built for arm64. It is 2.54.3-1+neo6 (`../2.54.3-1+neo6`) moved to Debian's 2.54.5-1, which has
the fix for CVE-2026-146739 (fixed in Debian from 2.54.4-1): 2.54.3-1+neo6, held at priority 1001 by
`archive/vibeos-builds.pref` up to 0.2.4, kept phones below it. The pin is now at Debian's own priority, 500, so the
higher version wins: this build while it is on Debian's newest, Debian's as soon as Debian has a newer one, and never
a downgrade (`archive/check-builds-pin.sh` checks it against the real indexes). The patches do what they did on 2.54.2
and 2.54.3; see `../2.54.2-2+neo6` for each one.

| Patch | What it does |
| --- | --- |
| `touch-scroll-resample.patch` | GTK: touch scrolling resampled to the frame clock (a 240 Hz touchscreen sent 0-3 scroll steps per frame) |
| `gtk-full-refresh-rate.patch` | GTK: pages render at the display's refresh rate, not near 60 fps |
| `cross-gir-scanner-target.patch` | cross-building with clang: the GObject-introspection scanner is given the target |
| `display-link-panel-refresh.patch` | the display link at the panel's real rate: the KMS connector found by name, rotated panels, the screen off and on, GTK's timer fallback at the monitor's rate |
| `kinetic-fling-android.patch` | touch fling as on Android: OverScroller's spline, VelocityTracker's velocity |
| `display-link-frame-clock.patch` | GTK: the display link ticks on the window's GTK frame clock, not on its own vblank thread |
| `gtk-dmabuf-release-on-texture-destroy.patch` | GTK: a DMA-BUF buffer goes back to the web process only once GTK has dropped every texture built on it |
| `gtk-dmabuf-release-never-waits-forever.patch` | GTK: that release never waits forever, and the web process holds at most 6 buffers |

`series` lists them in order. They go after Debian's own `debian/patches/series`.

## From 2.54.3-1 to 2.54.5-1

Seven of the eight are 2.54.3-1+neo6's byte for byte and apply to 2.54.5 without fuzz. The eighth,
`cross-gir-scanner-target.patch`, changes the same lines as before; only its hunk's last line of context moved:
2.54.5 appends `GI_SCANNER_DISABLE_CACHE=1` to the scanner's environment after the lines it changes (its header says
so). Of 2.54.5's other changes to the sixteen files the patches touch, only `FindGI.cmake`'s and one unrelated line of
`WebKitWebViewBase.cpp` come near them. Debian's packaging changes between 2.54.3-1 and 2.54.5-1 are for armhf only.

`debian.diff` changes the same lines of `debian/rules` as 2.54.3-1+neo6's (GTK 4 flavour only, `-g0`, ARMv8.2
without RCpc, the cross-building fixes), made against 2.54.5-1's `debian/rules`, where the second and third hunks sit eight
lines higher.

## Base

Debian source package `webkit2gtk` 2.54.5-1 (`webkit2gtk_2.54.5-1.dsc`, sha256
`d0a013491f094d397b13f4d3257acee39baec2ae49d5b2ef471e246ef068e322`), fetched through sid's signed index.

## Checked against the build

Built 2026-12-17 (18:24 to 20:13 UTC) on the WebKit lane's host in an overlay over its sid chroot (Clang 21.1.8,
GTK 4.24.1+ds-1): `dpkg-buildpackage -a arm64 -B -d -Pcross,nocheck,nodoc`, `parallel=4`, in a systemd scope with a
12 GB memory cap and the lowest CPU and I/O weight, while the services on that host were checked every five minutes
(their latency never moved). The tree's `debian/patches/series` was Debian's unchanged followed by this `series`,
each patch byte for byte the one here, and its `debian/rules` differed from Debian's 2.54.5-1 by exactly
`debian.diff`. `libwebkitgtk-6.0.so.4.19.8` holds the last patch's message ("AcceleratedSurface: no buffer given back
by the UI process"). The packages' dependencies are Debian's 2.54.5-1's but for their own version and `libjxl0.11`
(Debian's has `libjxl0.13`: the chroot is from 2026-11-30, as for 2.54.3-1+neo6; `libjxl0.11` is still in sid). In
the same chroot, apt as an arm64 phone with nothing installed, Debian sid and the VibeOS archive: with 0.2.4's pin the
candidate is 2.54.3-1+neo6, with the new one Debian's 2.54.5-1, and with these packages added 2.54.5-1+neo6, which
installs. Its packages (sha256):

    409cad14c3b341261121866433c350d4f14b4fd06daf944adb96f92a7fccc4de  libjavascriptcoregtk-6.0-1_2.54.5-1+neo6_arm64.deb
    688a125771c9ff50d1d4e1a7180bcc0ad02f100d929aa69042fb45c4b790a014  libwebkitgtk-6.0-4_2.54.5-1+neo6_arm64.deb
    12341faf1f74e7511959de8f8f8881ee6c9419429f6e6186ccc31de17c8d88c7  gir1.2-javascriptcoregtk-6.0_2.54.5-1+neo6_arm64.deb
    5dacd3d3fa42bf2a73f89b7a9f2b721847f57a4338c05533d8a8c28cb538741d  gir1.2-webkit-6.0_2.54.5-1+neo6_arm64.deb
    69514d28df41c72d573e6c6f3153ae102b9bea9c2ac2852d17e35e3bc6d1b6ec  libjavascriptcoregtk-6.0-dev_2.54.5-1+neo6_arm64.deb
    b3ebab1e054a353f6b2b564f9c89cb327bb4215efa1766b770f24529f622b271  libwebkitgtk-6.0-dev_2.54.5-1+neo6_arm64.deb

They are not published: phones get Debian's 2.54.5-1 until they are.
