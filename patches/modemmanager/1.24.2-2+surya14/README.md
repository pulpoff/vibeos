# ModemManager 1.24.2-2+surya14

[1.24.2-2+surya11](../1.24.2-2+surya11/)'s eleven patches, byte for byte (the build the apt archive's `forky/system`
and the Galaxy S10e had on 2026-12-21), and 0012, which gives the Galaxy S10 family a network mode: Settings' Mobile
network > Network mode, as on the POCO X3 NFC. Which modes are offered is the device's choice, from what `+WS46=?`
lists: on the S10 family exynos-cpd lists Automatic, 2G only, 2G/3G and 4G only.

| Patch | What it does |
| --- | --- |
| `0001-qmi-retry-answer-while-call-in-setup.patch` | QMI: retry answering while a call is still in setup |
| `0002-generic-net-port-cgact.patch` | generic bearer: connect a net port tagged `ID_MM_NET_CGACT` with `+CGACT` and `+CGCONTRDP` |
| `0003-generic-net-port-data.patch` | generic plugin: a net port tagged `ID_MM_NET_CGACT` is a data port |
| `0004-netlink-transaction-use-after-free.patch` | netlink: don't call a transaction's completion function after freeing it |
| `0005-qmi-bind-wds-clients-to-primary-subscription.patch` | QMI: bind each bearer WDS client to the primary subscription |
| `0006-qmi-activate-primary-gw-provisioning-session.patch` | QMI: activate the primary GW provisioning session when there is none |
| `0007-qmi-retry-start-network-while-emm-not-ready.patch` | QMI: retry Start Network while EMM is not ready right after attach |
| `0008-qmi-short-timeout-for-init-location-indications.patch` | QMI: wait 1 s, not 10 s, for the two location indications read during modem init |
| `0009-skip-unmapped-carrier-config-and-recheck-registration-sooner.patch` | skip the carrier config load when there is no carrier mapping file; while connecting, recheck the registration every second |
| `0010-qmi-no-assisted-gps.patch` | QMI: GPS without assistance only (`GPS_NMEA`, `GPS_RAW`), never A-GPS (MSA, MSB) |
| `0011-base-call-send-dtmf-while-dialing-or-ringing-out.patch` | Call.SendDtmf while the call is dialing or ringing out too, not only once it is active |
| `0012-generic-ws46-network-modes.patch` | generic plugin: a modem whose AT port is tagged `ID_MM_WS46_MODES` gets its network modes from `+WS46` (supported from `+WS46=?`, current from `+WS46?`, set with `+WS46=<n>`) |

`series` lists them in order. Debian's 1.24.2-2 has no `debian/patches` of its own.

## Why 0012

The S10 family's modem (the Exynos 9820's CP) speaks Samsung IPC, not AT. Its `/dev/wwan0at0` is bridged to
`exynos-cpd` in vibeos-device-s10e, which translates the AT that ModemManager's generic plugin sends. The generic
broadband modem has one mode combination, every mode it finds (`+WS46=?`, `*CNTI`, `+CEREG=?`, `+C5GREG=?`). It cannot
read or set the current one, so Settings had no row to show. 0012 adds `MMBroadbandModemWs46` to the generic plugin:
its combinations are the values `+WS46=?` lists (3GPP TS 27.007 5.9), each with no preferred mode. `+WS46?` reads
the current one and `+WS46=<n>` sets it; `ANY` sets the union of the combinations offered. The plugin creates one only
for a modem whose AT port carries the udev property `ID_MM_WS46_MODES=1`, a tag like `ID_MM_NET_CGACT`. Every other
generic modem is created as before. vibeos-device-s10e tags the CP's AT port, and its exynos-cpd answers `+WS46` with
the CP's own network mode, NET 08:0a (`image/s10e/exynos-cpd-ws46.diff`, `image/s10e/78-exynos-cp-net.rules`). Either
half alone changes nothing.

New helpers in `mm-modem-helpers.c`: `mm_3gpp_parse_ws46_read_response` (25 is 2G+3G+4G on a modem with 4G, 2G+3G on
one without, as the Telit code reads it) and `mm_3gpp_ws46_from_modes`, each with a test in `test-modem-helpers`.

0012 also applies to [1.24.2-2+surya13](../1.24.2-2+surya13/)'s series as its 0023 (checked with `patch -F0`: no fuzz,
one hunk of the test file 19 lines further down). So a later build for all the phones can carry it after +surya13's
22 patches.

## Base

Debian source package `modemmanager` 1.24.2-2 (`modemmanager_1.24.2-2.dsc`, sha256
`51f3682ceb1f0ba154107d9cf2f75218b332823be19302c875d8d6874f1694a2`).

## Rebuild

    apt-get source modemmanager=1.24.2-2    # or dget the .dsc from snapshot.debian.org
    cd modemmanager-1.24.2
    mkdir -p debian/patches
    cp PATCHES/modemmanager/1.24.2-2+surya14/*.patch debian/patches/
    cp PATCHES/modemmanager/1.24.2-2+surya14/series debian/patches/series
    dch -v 1.24.2-2+surya14 -D unstable "VibeOS: network modes with +WS46 for the Galaxy S10 family"
    DEB_BUILD_PROFILES="nocheck nodoc" DEB_BUILD_OPTIONS="nocheck nodoc" \
        dpkg-buildpackage -b -uc -us        # on arm64 (or in an arm64 chroot)

The trial build, 1.24.2-2+surya14~t1 (2026-12-21), was made this way: in +surya11's arm64 Debian sid build chroot,
with +surya11's changelog plus one entry, then `meson test` in its build directory.

## Shipped in

Not yet. Built 2026-12-21 as the trial 1.24.2-2+surya14~t1 for the Galaxy S10e, with vibeos-device-s10e 0.1.8+5. To
ship it in the apt archive for every phone, it must be built without `~t1`. A phone without the tag, such as the POCO
X3 NFC, whose QMI modem the generic plugin does not drive, gets +surya11's behaviour.

## Licence

GPL-2.0-or-later (the daemon and its plugins, which these patches change); libmm-glib is LGPL-2.1-or-later. See
Debian's `debian/copyright`.

## How this set was checked

0001-0011 are +surya11's files, byte for byte, and `series` lists 0012 after them. On the desk (x86-64, a minimal meson
build of the patched tree), `test-modem-helpers` passes, the new WS46 tests included. In an end-to-end run,
ModemManager in test mode took exynos-cpd's own AT code, with the diff applied and a fake CP behind it, as a virtual
port; a test-only hook, not in 0012, stood in for the udev tag. It read the six combinations and the current one. It
set each of the six; the fake CP got NET 08:0a SET with 08, 0a, 01, 02, 03 and 0b; and the mode read back each time.
It refused 4G-preferred and 2G+4G as unsupported. A CP that left every other GET unanswered was asked again.
Without the tag, the same run gave what the S10e shows today: with the old exynos-cpd, gsm-umts and 4G only; with
the new one, LTE added to the capabilities and one combination, 2G+3G+4G.

The arm64 trial build (2026-12-21): `meson test` 32 of 32 OK, test-modem-helpers included; the compiler warned about
nothing new (the same four `-Wdiscarded-qualifiers` lines as +surya11's build). sha256 of the three packages the
phones install:

    2484a68778ba2a226bc6dca5004a52f0c1e0e7e0c1b93ef05b09713b43249f87  modemmanager_1.24.2-2+surya14~t1_arm64.deb
    15d028ed1bebe3a6b3f2b3fdeaa804c90d54d719844ef9db166080fef9c50c90  libmm-glib0_1.24.2-2+surya14~t1_arm64.deb
    f19b550c8ece9eb4c0206ef3a12e096a51611431b12bafc8d30ecede0b9b2d6f  gir1.2-modemmanager-1.0_1.24.2-2+surya14~t1_arm64.deb
