# iio-sensor-proxy 3.9-1+vibeos3

[3.9-1+vibeos2](../3.9-1+vibeos2/) plus one patch: PROXIMITY_NEAR_LEVEL is read as a decimal, so that the Galaxy S9's
and the S10 family's proximity sensor can read near (the screen off at the ear in a call, 2026-12-24). Debian's
`iio-sensor-proxy` 3.9-1 with four patches, built against Debian's libssc 0.4.4-2.

| Patch | What it does |
| --- | --- |
| `vibeos-sensors-found-while-calls-come-in.patch` | as in vibeos1 |
| `vibeos-ssc-light-smoothing.patch` | as in vibeos1 |
| `vibeos-ssc-one-open-or-close-at-a-time.patch` | as in vibeos2 |
| `vibeos-proximity-decimal-near-level.patch` | the iio-poll-proximity driver reads PROXIMITY_NEAR_LEVEL (and `in_proximity_nearlevel`) as a decimal (`g_ascii_strtod`, whatever the locale), where it read a whole number. A whole level gives the same thresholds as before. Two integration tests: a 0/1 sensor at 0.5, and a whole level in udev. |

`series` lists them in order.

## Why

iio-poll-proximity polls `in_proximity_raw` every 700 ms. It takes near as a reading above the level, by 10 % from far
and under it by 10 % from near: `raw > level * (last_raw > level ? 0.9 : 1.1)`.

The Samsung sensor hub (the bcm4775 driver, the S9 and the S10 family) gives in `in_proximity_raw` its own decision:
0 far, 1 near. No whole level works for that:

- At level 1, near needs a reading above 1.1, and the hub never reads more than 1. The S10e's rule has had
  `PROXIMITY_NEAR_LEVEL="1"` since its sensors came in: HasProximity true, ProximityNear never true.
- At level 0 the sensor is left out ("no PROXIMITY_NEAR_LEVEL udev property"), and a level of 0.5 read as a whole
  number is 0. The S9's test showed that: HasProximity false.

At 0.5, the hub's 1 is near from far (1 > 0.55) and its 0 is far from near (0 < 0.45).

`image/s10e/61-s10e-sensors.rules` sets 0.5, and the S10e's device package depends on this version: an older one
leaves the sensor out at 0.5, and `s10e-sensors` would then take the hub for broken and rebind it at each screen-on.
The S9's device rule (in bring-up) is 0.5 as well.

## Base

Debian source package `iio-sensor-proxy` 3.9-1 (`iio-sensor-proxy_3.9-1.dsc`, sha256
`92fa4df9f49c8c1596dad44b44212ba30f4958acf86327dec215548ffaa716bd`).

## Rebuild

    apt-get source iio-sensor-proxy=3.9-1   # or dget the .dsc from snapshot.debian.org
    cd iio-sensor-proxy-3.9
    mkdir -p debian/patches
    cp PATCHES/iio-sensor-proxy/3.9-1+vibeos3/*.patch debian/patches/
    cp PATCHES/iio-sensor-proxy/3.9-1+vibeos3/series debian/patches/series
    # debian/changelog: vibeos2's entries (../3.9-1+vibeos2/README.md), then
    dch -v 3.9-1+vibeos3 -D unstable "VibeOS: PROXIMITY_NEAR_LEVEL read as a decimal"
    dpkg-buildpackage -b -uc -us -d         # on arm64 (Debian sid), with libssc-dev 0.4.4-2

Then `image/build-device.sh`'s `ssc_iio` can take the new file, if the SSC devices' kits are to have it:
`SSC_IIO_SHA256`, and the version it checks and names, go to 3.9-1+vibeos3. The Galaxy devices get it from the archive.

## Built

`iio-sensor-proxy_3.9-1+vibeos3_arm64.deb`, sha256 `6a287553ca6f420e8018197157f7752d9e9a5332ea9ef5392015a0e14cbacc5b`
(2026-12-24). It was built as vibeos2 was, at vibeos2's build path (`/br/iio/iio-sensor-proxy-3.9`): Debian's 3.9-1
source, this series and a changelog entry over vibeos2's, `dpkg-buildpackage -b -uc -us -d`, in the desk's arm64 sid
chroot through `rbuild-arm64` (gpu), with the -dev debs vibeos2's build installed (libssc-dev 0.4.4-2.1, systemd-dev
262.2-1, polkit's 128-1 -dev and their dependencies, from vibeos2's overlay). Its Depends and its file list are
vibeos2's; the compiler gave vibeos2's one warning (an unused `i` in `iio-sensor-proxy.c`), and the package's unit
tests (mount matrix, comma decimal separator) pass. The archive should get this file, byte for byte.

## How this set was checked

- **A PC build** of the same tree (vibeos2's series and this patch, `-Dssc-support=disabled`, `-Wall`): no new
  warning. Upstream's integration tests ran against umockdev's fake sysfs and udev, and python-dbusmock as polkitd, on a
  private bus: all 22 pass, the two new ones among them. Upstream's proximity tests (a level of 128 in
  `in_proximity_nearlevel`, `in_proximity_raw` and `in_proximity0_raw`, input proximity) pass as before.
- **On vibeos2**, the same new tests: the 0/1 sensor at 0.5 fails (the daemon finds no sensor and does not start), and
  the whole level in udev passes.
- Not changed: the hysteresis follows the last raw reading, not the last state, as upstream has it. A reading between
  the level and 10 % above it turns near on the second poll.

## Licence

GPL-3, as `src/iio-sensor-proxy.c`, the drivers and `COPYING`; see Debian's `debian/copyright`.
