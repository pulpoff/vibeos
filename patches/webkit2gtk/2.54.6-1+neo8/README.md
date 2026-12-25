# WebKitGTK 2.54.6-1+neo8

The WebKitGTK 6.0 (GTK 4) for VibeOS 0.3.1: Debian's `webkit2gtk` 2.54.6-1 (a new upstream release, urgency high,
in sid since 2026-12-24) with the same eight patches and changed `debian/rules` as 2.54.5-1+neo7, cross-built for
arm64. It follows Debian's newer release; nothing else changes.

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

`series` lists them in order; they go after Debian's own `debian/patches/series` (2.54.6-1 has one,
`find-gstreamer.patch`, besides the ones 2.54.5-1 had). `debian.diff` changes `debian/rules` as +neo7's did: GTK 4
flavour only, `-g0`, `-march=armv8-a+crc+crypto -mtune=cortex-a76` (ARMv8.0 with CRC and crypto: every VibeOS phone,
the Galaxy S9's Exynos 9810 among them), the cross-building fixes.

## From 2.54.5-1 to 2.54.6-1

All eight patches and `debian.diff` are +neo7's byte for byte, and apply to 2.54.6-1 in series order with quilt at
fuzz 0, without offsets.

## Base

Debian source package `webkit2gtk` 2.54.6-1 (`webkit2gtk_2.54.6-1.dsc`, sha256
`46f25eae7c848c293001f941cff9c3bbb0e26b16d1bca74e2d0ad47bbadc5e6b`), fetched through sid's signed index (InRelease
good, Sources.xz by hash).

## The build

On the WebKit lane's host (gpu3) in a throwaway overlay over its sid chroot, as +neo1 to +neo7:
`dpkg-buildpackage -a arm64 -B -d -Pcross,nocheck,nodoc`, `parallel=4`, nice 19, idle I/O, in a transient unit with a
12 GB memory cap and no swap, a guard probing the host's services every five minutes and stopping the build if they
suffer (work/release-031-20261225/webkit-neo8/kit).
