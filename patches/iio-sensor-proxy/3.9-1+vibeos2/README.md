# iio-sensor-proxy 3.9-1+vibeos2

[3.9-1+vibeos1](../3.9-1+vibeos1/) plus one patch: it stops the SIGSEGV of the Xiaomi Pad 5's iio-sensor-proxy, which
died as Compass claimed the compass on 2026-12-19. Debian's `iio-sensor-proxy` 3.9-1 with three patches, built
against Debian's libssc 0.4.4-2.

| Patch | What it does |
| --- | --- |
| `vibeos-sensors-found-while-calls-come-in.patch` | as in vibeos1 |
| `vibeos-ssc-light-smoothing.patch` | as in vibeos1 |
| `vibeos-ssc-one-open-or-close-at-a-time.patch` | each SSC driver (accelerometer, light, proximity, compass) opens and closes its sensor one call at a time. A claim, release or client leaving during an open only records the state it asked for, and the open or close under way reaches it once it returns. A sensor closed meanwhile (removed, the daemon stopping) is freed then. A sensor that cannot be made is no device, where it was one that crashed at its first claim. The sensor object is let go of after libssc's measurement idles, which hold it without a reference. |

`series` lists them in order.

## The crash

libssc's `_sync` calls wait for the sensor core by running the main loop. That loop also takes D-Bus calls, so
a release, another claim or a client leaving the bus called a driver's `set_polling` again while its open was still
waiting for the sensor's first report.

- **Nested close.** A close under the open disabled the sensor. The first report never came, and the open spun in
  libssc's wait at 100 % CPU for good. The Mi Pad's daemon had used 11 min 44 s of CPU in 1 h 35 min.
- **Nested open.** An open over a pending open overwrote libssc's `priv->report_id`. When the first report came, the
  outer open disconnected the inner open's report handler instead of its own, and freed its own context. Its handler
  stayed connected, so the next report read freed memory: a heap-use-after-free at `libssc-sensor.c:283`
  (`report_received`). A plain build shows only a bare SIGSEGV, as the tablet's journal did.

A single plain ClaimCompass is enough once an earlier open was left pending (a client claimed and left, or released,
before rotv's first sample). That is the likeliest match for the tablet: Info, which claims the compass on its
Sensors tab, had started at 02:41.

## Base

Debian source package `iio-sensor-proxy` 3.9-1 (`iio-sensor-proxy_3.9-1.dsc`, sha256
`92fa4df9f49c8c1596dad44b44212ba30f4958acf86327dec215548ffaa716bd`).

## Rebuild

    apt-get source iio-sensor-proxy=3.9-1   # or dget the .dsc from snapshot.debian.org
    cd iio-sensor-proxy-3.9
    mkdir -p debian/patches
    cp PATCHES/iio-sensor-proxy/3.9-1+vibeos2/*.patch debian/patches/
    cp PATCHES/iio-sensor-proxy/3.9-1+vibeos2/series debian/patches/series
    dch -v 3.9-1+vibeos2 -D unstable "VibeOS: SSC sensors opened and closed one call at a time (a SIGSEGV on a quick claim and release)"
    dpkg-buildpackage -b -uc -us            # on arm64 (Debian sid), with libssc-dev 0.4.4-2

Then `image/build-device.sh`'s `ssc_iio` takes the new file: `SSC_IIO_SHA256`, and the version it checks and names,
go to 3.9-1+vibeos2.

## Built

`iio-sensor-proxy_3.9-1+vibeos2_arm64.deb`, sha256 `d22bbcbd19fad279828d59c66e2713b7555eceb194bd8e9942c865a7395d2730`
(2026-12-19; `SSC_IIO_SHA256` in `image/build-device.sh`). It was built from 3.9-1+vibeos1's tree with this series and
a changelog entry, by `dpkg-buildpackage -b -uc -us -d`. The build ran in the desk's arm64 sid chroot, under an overlay
of its own, with Debian's libssc-dev 0.4.4-2.1, systemd-dev 262.2-1 and polkit's 128-1 -dev added. `-d` skips
gtk-doc-tools and libgtk-3-dev. They serve only the docs and the GTK test programs, which the default options
(`gtk_doc`, `gtk-tests` false) leave out. Its Depends and its file list are vibeos1's, and the compiler gave the one
warning vibeos1's build did (an unused `i` in `iio-sensor-proxy.c`). The archive should get this file, byte for byte. A
device that has it from a kit then has the same 3.9-1+vibeos2 the archive offers.

## How this set was checked

Before it is built for arm64, the set was checked on a PC build of the same source.

- **Setup.** Debian 3.9 with the three patches, built with `-Wall` (no new warnings). It ran against libssc 0.4.4's
  own QMI/QRTR mock of the sensor core, on a private D-Bus, with umockdev's fastrpc device and a mock polkitd.
- **Sequences.** Clients claimed and released the compass and the accelerometer in nine sequences. The mock waited
  1 s before rotv's first sample, as the sensor core does. The sequences:
  - one claim;
  - claim, release and claim before the first sample;
  - a client claiming and leaving mid-open, with and without a claim after;
  - two clients interleaved;
  - the device removed mid-open and while streaming.
- **vibeos1.** Four sequences crashed (ASan: `report_received`, `libssc-sensor.c:283`), and two left the daemon
  spinning.
- **vibeos2.** All nine ran clean, in an ASan build and a plain `-O2` build. The repeats and timing variants did too.
  - The nested release and claim fold into the open already under way.
  - A sensor nobody holds is disabled once its first sample comes.
  - A claim pending on a removed device is answered with an error.
- **Upstream tests.** 26 of 27 pass. `test_ssc_light` fails as on vibeos1: the light smoothing never reports the
  mock's exact level.

The reproducer is not in this tree (a desk's `brightness-rule-src/repro/`).

**Left as they are (libssc, not this patch):**

- `sensor_open_ready`'s error path frees the task while the report handler stays connected. A sensor core that
  refuses an enable would still be a use-after-free.
- An open whose first sample never comes still waits for good. That is libssc's wait, which has no timeout.

## Licence

GPL-3, as `src/iio-sensor-proxy.c`, the drivers and `COPYING`; see Debian's `debian/copyright`.
