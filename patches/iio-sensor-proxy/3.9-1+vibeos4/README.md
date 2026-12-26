# iio-sensor-proxy 3.9-1+vibeos4

[3.9-1+vibeos3](../3.9-1+vibeos3/) plus one patch: a udev property, PROXIMITY_POLL_MS, for how often the
iio-poll-proximity driver reads the sensor while it is claimed. The Galaxy S10 family's and the S9's screen off at the
ear in a call followed the sensor up to 700 ms late each way (the S10e's first test call, 2026-12-24: "a bit slow").
Debian's `iio-sensor-proxy` 3.9-1 with five patches, built against Debian's libssc 0.4.4-2.

| Patch | What it does |
| --- | --- |
| `vibeos-sensors-found-while-calls-come-in.patch` | as in vibeos1 |
| `vibeos-ssc-light-smoothing.patch` | as in vibeos1 |
| `vibeos-ssc-one-open-or-close-at-a-time.patch` | as in vibeos2 |
| `vibeos-proximity-decimal-near-level.patch` | as in vibeos3 |
| `vibeos-proximity-poll-interval.patch` | PROXIMITY_POLL_MS, in ms: the driver's poll interval while the sensor is claimed. Without it, or under 20 ms, 700 ms as before. An integration test: a sensor at 50 ms follows six changes within 0.4 s each. |

`series` lists them in order.

## Why

iio-poll-proximity reads `in_proximity_raw` on a fixed 700 ms timer from the claim to the release. The S10e's
journal of its first test call shows the rest of the way from a reading to the screen is short:

- near: the shell's cover at 03:38:10.527, the panel in its low power mode at 10.801 (an 80 ms fade first: now none);
- far: the shell's uncover at 03:38:12.878, the panel out of its low power mode at 12.881.

The sensor hub (bcm4775) reports proximity every 200 ms while it is on: its interrupts went from 52 to 80 in 5 s
when the sensor was read (2026-12-24, read-only). So the 700 ms poll, 350 ms on average and 700 ms at worst, was most of
the delay each way. `image/s10e/61-s10e-sensors.rules` sets 50 ms: 25 ms on average after the hub's report. The
sensor is read only while it is claimed, and the shell claims it only in a call at the ear (`extension/proximity.js`);
each read is a sysfs read of the hub's last report.

## Base

Debian source package `iio-sensor-proxy` 3.9-1 (`iio-sensor-proxy_3.9-1.dsc`, sha256
`92fa4df9f49c8c1596dad44b44212ba30f4958acf86327dec215548ffaa716bd`).

## Rebuild

    apt-get source iio-sensor-proxy=3.9-1   # or dget the .dsc from snapshot.debian.org
    cd iio-sensor-proxy-3.9
    mkdir -p debian/patches
    cp PATCHES/iio-sensor-proxy/3.9-1+vibeos4/*.patch debian/patches/
    cp PATCHES/iio-sensor-proxy/3.9-1+vibeos4/series debian/patches/series
    # debian/changelog: vibeos3's entries (../3.9-1+vibeos3/README.md), then
    dch -v 3.9-1+vibeos4 -D unstable "VibeOS: PROXIMITY_POLL_MS, the proximity poll interval"
    dpkg-buildpackage -b -uc -us -d         # on arm64 (Debian sid), with libssc-dev 0.4.4-2

## Built

`iio-sensor-proxy_3.9-1+vibeos4_arm64.deb`, sha256 `63fd957f58967d995c36ce439f28e9d37b465ad315823fdb1b6a975232882fbb`
(2026-12-24), built as vibeos3 was: at its build path (`/br/iio/iio-sensor-proxy-3.9`), with its -dev debs, in the
desk's arm64 sid chroot through `rbuild-arm64` (gpu2). Its Depends and its file list are vibeos3's; the compiler gave
the one old warning, and the package's unit tests pass. The archive should get this file, byte for byte.

## How this set was checked

- **A PC build** of the same tree (`-Dssc-support=disabled`, `-Wall`): no new warning. Upstream's integration tests
  against umockdev and python-dbusmock as polkitd, on a private bus: all 23 pass, the new one among them (three runs
  of it in a row). On vibeos3 the new test fails, its 700 ms poll too slow for it.

## Licence

GPL-3, as `src/iio-sensor-proxy.c`, the drivers and `COPYING`; see Debian's `debian/copyright`.
