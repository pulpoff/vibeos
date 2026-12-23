# VibeOS installer images

The tools that make the installer images on [vibeos.top/releases](https://vibeos.top/releases): one **system zip**
for every phone, and a **device zip** for each phone. LineageOS's recovery installs them one after the other, in the
same session, with `adb sideload`.

| | |
|---|---|
| `build-base.sh` | the base image the system image starts from: Debian sid and Mobian staging with `mmdebstrap` (`base/`: the package list, the apt pin) |
| `build-chroot.sh`, `build-mutter.sh`, `build-mobile.sh`, `mutter-patches-marker.sh` | an arm64 build chroot; mutter 51.0-3+gp1 in it (`MUTTER`); GNOME Shell mobile in `/opt/gnome-mobile` (`MOBILE`); the list of mutter patches each mutter build installs (`share/vibeos/mutter-patches`) |
| `build-system.sh` | the system image (root file system): Debian sid, GNOME Shell mobile, VibeOS's packages, the first-boot units |
| `build-zips.sh` | the zips: `system`, or a device (`s10e`, `s5e`, `poco`, `s20`) from what `build-device.sh` made, or `full s10e`/`full s20`/`full poco`/`full s5e`/`full nabu`: both in one zip (see "The one-zip install" and "How to build the one-zip installers") |
| `full-device.sh` | the device folder of a one-zip install, from the device package as the archive published it, the GNSS packages, the boot pieces and an overlay (see "The one-zip install") |
| `poco-kernel.py` | the POCO X3 NFC's device folder with another build of its kernel: the modules and device trees in its device package and payload, the kernel, device trees and initrd modules in its ESP (see "How to build the one-zip installers") |
| `build-device.sh` | the device half of our four devices (S10e, POCO X3 NFC, Tab S5e, S20 FE): device package, payload, boot images |
| `build-apt-device.sh` | a device folder's package split for the apt archive: `vibeos-device-DEVICE`, `vibeos-kernel-KVER` (the modules), `vibeos-kernel-DEVICE` |
| `nura/` | `nura-to-vibeos`: a device zip for any phone [Nura](https://nura.eco) (postmarketOS) has a build for |
| `zip/` | the installers that run in recovery: `system-install.sh`, `device-install.sh`, `vibeos-lib.sh` (shared), the updater-scripts |
| `rootfs/` | what every system image starts with: `vibeos-growroot`, `vibeos-device-setup`, the SSH host-key and snakeoil-certificate units, `vibeos-usb-net` (USB network 172.16.42.1 on the gadget port: developer images only, `VIBEOS_DEV=1`) |
| `kit/` | the home screen (`home-layout.json`, `90-rom-home.gschema.override`), the GNOME apps removed, the shell drop-in |
| `splash/vibeos/` | the boot splash of every device: Plymouth's `vibeos` theme (the VibeOS logo on black), each device's panel picture, and the S10e's and S20's power-on `logo.jpg` for `up_param` (the same picture); `make-boot.py` makes them from `vibeos-logo.svg`; `keep-theme.preinst` and `keep-theme.postinst` go into every device package's scripts, so that an upgrade keeps a theme the user chose. The POCO starts Plymouth in its ESP's initrd (the k22 ROM's, never rebuilt): `poco/vibeos-initrd-theme` gives that initrd the chosen theme and changes nothing else in it, the build on `esp.img`, `poco/vibeos-esp-splash` on the phone (the device package's postinst and trigger, and `vibeos-esp-splash.path` when `plymouthd.conf` changes). The S5e's and the Mi Pad's initramfs have no Plymouth |
| `s20/` | the Galaxy S20 FE's initramfs, built into its kernel (`init`, `build-initramfs.sh`, `reboot2.c`), and its boot image: `make-boot.sh` makes it, `check-boot.py` checks what it starts |
| `src/` | `s10e-part` (the zips' GPT tool, `vibeos-part` in the zip) and `s10e-logo` (the S10e's and S20's power-on logo): `make -C image/src` |
| `get-update-binary.sh` | LineageOS's updater out of a LineageOS build zip (not in this repository: it is LineageOS's) |
| `test/` | `usbnet-test.sh`: `vibeos-usb-net` against a fake configfs on the host; `zip-test.sh`: the zips run by LineageOS's real updater on fake disks; `setup-test.sh`: the first boot's device setup in a chroot; `compare-rootfs.sh`: two system images' packages, /etc and /opt side by side; `mutter-patches-marker-test.sh`: the list of mutter patches the mutter builds install (`mutter-patches-marker.sh`), on fake build records; `qemu-boot.sh`: a system image booted in qemu (virt) up to the session; `device-audit.sh`: what a device folder would publish of the build machine, kernels decompressed first; `splash-upgrade-test.sh`: a device package's boot splash over an upgrade, by the real dpkg in a made-up root; `machine-info-upgrade-test.sh`: a device package's `/etc/machine-info` over an upgrade (kept where the Tab S5e's packages up to 0.1.8 shipped it, its `CHASSIS` the package's), the same way; `esp-splash-test.sh`: the POCO's ESP initrd given the chosen theme on a loop disk laid out as its "linux" partition (root, `sudo`); `esp-dtb-test.sh`: `poco/vibeos-esp-dtb`, the release's device trees put on an upgraded POCO's ESP, held back and checked on the next start, on the same kind of disk (root, `sudo`); `hexagonrpcd-limit-test.sh`: the POCO's ADSP FastRPC servers with `poco/hexagonrpcd-start-limit.conf` (`systemd-analyze verify` in a root of its own) and `poco/surya-sleep-resume` against stand-ins (see "Known issues") |
| `local.conf.example` | the settings every script reads from `image/local.conf` (git ignores it) |

## How an installation works

1. **The system zip** (`zip/system/updater-script`: `install.sh auto system`, from 0.1.8) asks nothing, and it
   ERASES EVERYTHING on the internal storage: VibeOS takes Android's data partition (`userdata`), renamed `linux`
   and extended to the last usable block of its disk, the root file system itself (ext4, label `vibeos`), as 0.1.6's
   "whole data partition" left it. An earlier `linux` behind userdata goes; an earlier `linux` or `vibeos` directly
   in front of it is kept and extended over it instead (`vibeos-part whole`); with no userdata, an earlier `linux` or
   `vibeos` is used again. On the devices of the one-zips it takes that device's layout: the S20 FE's partition is
   named `vibeos` (and its device zip runs first, see "Device zips"), the POCO X3 NFC's `linux` gets a partition table
   of its own (an ESP and the root, as the POCO's boot needs), the Tab S5e's root goes into `userdata` itself (labelled
   `gts4lv_root`). Before anything is written it stops, changing nothing and saying why: when the zip is read from the
   internal storage (a path under `/data` or `/sdcard`, a block map, or an open file there), when no userdata and no
   earlier VibeOS partition is there, when the partition table cannot be read whole (`vibeos-part plan-whole`, and
   the copy below), and on the S10e and the S20 FE when the recovery's `dd` has no O_DIRECT (any other device then
   writes through the page cache). It keeps the partition table from before (`gpt-before.bin` and `.txt`, as the
   POCO's one-zip: GOING BACK in `INSTALL-system.txt`): 4 MiB into the partition until the root is written, then in
   the root, `/var/lib/vibeos/install/`; an install again takes the earlier root's copy. Where the recovery's kernel
   cannot take the new table while it runs (exit 3 of `vibeos-part`: something still holds userdata), it stops once,
   not as an error, after the table: restart into recovery and install the zip again, which then finds `linux` and
   installs into it. It ends with the marker of where the root is, read back from the storage: in the root
   `/etc/vibeos/installed-to`, and for this session `/tmp/vibeos.prop`: `kind`, `name`, `mode`, `size`, `image` and
   `device` as before, then `partnum` and `disk` (the partition's number and its disk), `label` and `uuid` (the root's
   ext4 label and UUID, the UUID the image's own); then the screen says that the device zip (part 2: kernel and boot)
   has to follow now, as without it the phone does not start. It leaves `full` unset (except for the Tab S5e's
   `userdata`), so a device zip does what it did after 0.1.6's whole data partition. Up to 0.1.6 it asked with the
   volume keys where VibeOS goes (a partition `linux` of an earlier install, a new partition cut from Android's data,
   the whole data partition, or an image file in Android's data: the `choose` step, still in `system-install.sh`);
   the POCO's asked nothing. Where the
   recovery's kernel enforces SELinux (LineageOS 22.2 on the POCO), both zips make it permissive while their loop
   devices exist, and enforcing again after. The root file system is in the zip in 1 GiB parts, because LineageOS's
   updater cannot extract an entry of 4 GiB or more; each part is checked against `vibeos-sums.txt` after it is
   written. The zips are deflated (`zip -6`; `zip-parts.py` unpacks every part of a new zip against its sum and
   prints the sizes). The updater does not extract the parts: `install.sh write N` streams part N from the package
   (the updater's third argument, `/sideload/package.zip` in adb sideload) with recovery's own `unzip -p` (ziptool,
   which checks the part's CRC) into toybox `dd oflag=direct`, to its place on the root's device, then reads it back
   with `iflag=direct` against its sum. LineageOS 22.2's recovery (toybox 0.8.11) has no `direct` flag ("bad
   iflag=direct"); 23's (0.8.12) and 24's (0.8.13) have it. Which recovery each one-zip needs, and what it does in
   an older one, is under "The recovery each one-zip needs" below. No loop device and no page cache where the flag
   is there: `package_extract_file` through loop
   devices over the root ran a Galaxy S10e (5.5 GB, LineageOS 23's recovery, no swap, nothing it may kill) out of
   memory into a kernel panic twice, the second time with the page cache flushed after every part. Deflated because
   that recovery's adb sideload (`minadbd`) keeps every byte it has served in memory: a stored 5.2 GB zip, read
   once with O_DIRECT, still ran it out of memory 4.5 GB in. As a backstop `prepare` caps the dirty pages (`vm.dirty_background_bytes`
   16 MiB, `vm.dirty_bytes` 64 MiB) and keeps `vm.min_free_kbytes` at 65536 or more, and `install.sh flush N`
   drops the root's device's pages (`blockdev --flushbufs`), then runs `sync` and `drop_caches` and logs the
   Buffers before and after; a failure there is only logged. `prepare` also starts a memory log that outlives a
   panic: every 5 s one line (MiB available, free, buffers, cached, mapped, dirty, writeback, anonymous, shmem,
   unreclaimable slab; the three biggest processes) to `/dev/pmsg0` and `/tmp/vibeos-mem.log`, with each part's
   start and end and each flush; after a panic it is in `/sys/fs/pstore/pmsg-ramoops-0`. `finish`, `abort` and any
   error stop it and put the old vm values back (kept in `/tmp/vibeos-vm.saved`). The tests give the recovery chroot a `/proc/sys/vm` of its own, so none
   of this reaches the desk. It leaves `/tmp/vibeos.prop` (where it wrote the system) for the device zip, and says to install the
   device zip next, in the same session.
2. **The device zip** (`zip/device-install.sh`, or `nura/zip/nura-install.sh` for a converted one) finds that root,
   unpacks its payload into it (the kernel's modules, all the firmware, the device's settings, its Debian packages
   for the first boot), and writes the boot image where the phone starts it: on the POCO X3 NFC the ESP inside
   `linux`, LineageOS 20261102's `dtbo` and `vbmeta` where others are there, and U-Boot in `boot`, so that every
   power-on starts VibeOS (LineageOS's recovery stays). Sideloaded alone onto an installed VibeOS, it replaces its
   own files and keeps the user's.
3. **The first start**: `vibeos-growroot` grows the file system to its partition or image file;
   `vibeos-device-setup` installs the device's packages offline, before GDM, and restarts once. Login: `user`,
   password `147147`.

### The one-zip install (Galaxy S10e, Galaxy S20 FE, POCO X3 NFC, Galaxy Tab S5e, Xiaomi Pad 5)

`build-zips.sh full s10e` (or `s20`, `poco`, `s5e`) puts the system zip and that phone's device zip into one,
`vibeos-VERSION-DEVICE.zip`, for a new user: it asks nothing and takes the whole phone. One updater-script
(`zip/full/updater-script.in`) runs, in order: the device installer's `check` (a boot partition, not on the
never-written list, with room for the boot piece; nothing written), the system installer's `auto` instead of its
menu, then the system zip's steps (`prepare`, the parts, `finish`) and the device zip's (`find`, `install`, `boot`),
then a restart. `auto` chooses without a question: with userdata, it and an earlier partition of VibeOS's name right
behind it (a dual-boot install's) become that partition up to the disk's last block (whole); with no userdata but
that partition (an earlier whole install, or one a restart cut short after the table was written), the system goes
into it again, its contents erased (existing); anything else is refused before anything is written. The partition is
named `linux` on the S10e and `vibeos` on the S20 FE (the name its initramfs, built into its kernel, and its U-Boot
boot). `full=1` in `/tmp/vibeos.prop` tells the device installer that on the S10e U-Boot goes to `boot` alone:
`recovery` keeps LineageOS's recovery, the way to install again (Volume Up + Bixby + Power). The S20's device part
writes only `boot` in any case. When recovery keeps Android's data mapped after unmounting it (metadata encryption),
the install stops after the table is written and says to restart into recovery and install the zip again: the
second run finds the partition and installs into it.

On the POCO X3 NFC the partition is `linux` with a GPT of its own inside (kind `nested`: the ESP, then the root), as
its U-Boot boots it: `auto` makes userdata and the `linux` behind it one `linux` and gives it that GPT, or uses an
earlier `linux` again, with that GPT or without it. Its U-Boot is built into LineageOS 22.2-20261102's boot image,
whose DTB the phone's ABL overlays with the `dtbo` partition under `vbmeta`; the one-zip install writes neither (nor
`recovery`): `check` reads both and refuses, before anything is written, unless they are that build's (their sums are
in the zip, the images are not), and the device part writes the ESP inside `linux` and U-Boot to `boot`. Its device
folder comes from `full-device.sh poco OUT` with `FULL_SRC` (the release's POCO device folder as published, checked
against its `SHA256SUMS`) and an overlay appended to that `payload.tar`, which may hold no path the payload or the
package has (there are no diversions of the device package on this path). `poco-kernel.py` first puts another build
of its kernel (7.2.15-surya) into a copy of that folder where the release carries its own: the modules in
`vibeos-device-poco` (a new version) and `payload.tar`, the ESP's kernel, device trees and initrd modules. The
package's `dtb/replaces` stays as it was, so an archive upgrade never puts the new device trees on an older ESP
kernel.
`full-device.sh poco` also gives that U-Boot VibeOS's logo for the one it draws at power-on (Debian's red swirl,
built in): `poco/uboot-logo.py` replaces the 200x200 8-bit BMP in `u-boot.bin` in place with Plymouth's own picture
(`splash/vibeos/poco/boot.png`) where U-Boot draws it, its colours on a palette of 256, nothing else of `u-boot.bin`
changed, and packs it with `mkrecovery.py` into the release's `boot.img` again (which the unchanged `u-boot.bin` must
give back byte for byte first). The U-Boot's source is not in this repository, so it is a swap, not a build.
LineageOS's recovery keeps "boot-recovery" in `misc` from its start until it is left through its menu, and the POCO's
ABL starts the recovery partition while `misc` says so: the one-zip, which restarts the phone itself, clears the
bootloader message's command, status and recovery fields (`dinstall.sh bcb`, `misc`'s first 832 bytes, read back)
as its last step; where that fails it does not restart, and the user's "Reboot system now" clears them.

The way back to Android on the POCO needs its own partition table again, and its maker's firmware is not known to put
one back. So before `auto` changes anything, `gpt_save` (`zip/vibeos-lib.sh`) keeps the table as it is: the
protective MBR, the primary header and entries and the backup entries and header, exactly those sectors (at the
POCO's 4 KiB sectors LBA 0-5 and the last 5; "LBA 0-33" would take in the first partitions), in `gpt-before.bin`,
and in `gpt-before.txt` the disk, the sector size, the LBAs, the sha256 and the two `dd` lines that put it back from
recovery's adb shell. It goes 4 MiB into what becomes `linux` (read back; a run after a restart finds it there, and
it outlives the inner GPT, the cleared first and last MiB and the ESP at 8 MiB), to
`/var/lib/vibeos/install/gpt-before.{bin,txt}` on the root and to `vibeos/` in the ESP. INSTALL-poco.txt's GOING
BACK gives the restore.

On the Galaxy Tab S5e Wi-Fi the root goes into userdata itself, the last partition (`inplace`: kind `part`, name
`userdata`, label `gts4lv_root`), and Android goes; the partition table is never written there. The tablet's eMMC
ignores writes to the primary table: r3's rename of userdata to `linux` (2026-12-08) reached only the backup half,
the tablet started with the old table and its initramfs found no `linux`. That initramfs (`s5e/init`, in the Linux
image at 34 MiB of `recovery`) boots a partition named `linux` that carries ext4, else a userdata whose ext4 label is
`gts4lv_root`, before it looks for the dual-boot install's image file in userdata. `finish` points the root's
`/etc/fstab` at `LABEL=gts4lv_root` while the root is mounted, then gives it that label last, after the last e2fsck,
read back: a stopped install leaves the tablet in the initramfs, never in a root without its fstab, and the device
part's `find` refuses a userdata without the label. An install again (userdata labelled `gts4lv_root`, or r3's
`vibeos`) takes the same path; an earlier `linux` (an install whose rename did stick) is used again (`existing`).
Samsung's bootloader starts
`recovery` while `misc` says boot-recovery and `boot` otherwise, and on this tablet both get U-Boot: `recovery` keeps
the dual-boot layout (U-Boot, LineageOS 22.2's recovery at 4 MiB, Linux at 34 MiB), from which U-Boot reads Linux and,
in its menu (Volume Down at power-on), LineageOS's recovery, the way to sideload again; `boot` gets the same U-Boot,
`recovery.img`'s first 4 MiB. `s5e/recovery-whole.sh RECOVERY UBOOT OUT` makes both from the release's dual-boot
`recovery.img`: U-Boot built by `s5e/build-uboot.sh` with `s5e/uboot-whole.env` (`uboot.env` without the Android
entry), and the slot's `/init` replaced; each swap is proved first by the unchanged rewrite giving the input back and
after by the reverse swap on the output giving it back again. The device part writes `boot` first (U-Boot, the rest
zeros, read back), then `recovery` region by region, each only where it differs, read back as a whole, then the copy
of the partition table into `recovery`'s last 512 KiB (the root starts at the first byte of its partition, so the
POCO's place 4 MiB into it is not free; `gpt_tail_at`), and keepmisc holds boot-recovery until the restart. `auto`
keeps that copy (here a record: the table does not change), and on an install again keeps the copy an earlier one
left there while the storage's primary half is still the one it holds (r3's copy, from before its rename reached the
backup half); the root gets one too. The device folder comes from `full-device.sh s5e OUT` with `FULL_DEBS` (the release folder's `debs/`,
the device's own builds of what Debian lacks among them), `FULL_BOOT` (`recovery.img`, `uboot.img`, `keepmisc`),
`zip/full/ov-018/s5e` (the units the tablet's configuration masks, its brightness keyfile, the panel's
`keep_power=0`, the keyboard's FPGA bitstream service) and `FULL_DCONF="local gdm"`: the package ships dconf keyfiles
but runs no `dconf update`, so `full-device.sh` compiles the databases from its keyfiles and the overlay's.
INSTALL-s5e.txt's GOING BACK gives the restore.
`full-device.sh s5e` also puts VibeOS's logo where Debian's red swirl was from power-on until Plymouth, as Plymouth's
own picture (`splash/vibeos/s5e/boot.png`), so the three stages show one picture: `s5e/boot-logo.py` replaces U-Boot's
built-in BMP (242x300, which U-Boot drew in the top right corner over Samsung's picture, since it is built without
`CONFIG_VIDEO_LOGO_GTS4LV` and does not clear the panel) in place, in its 73874 bytes, with an RLE8 BMP of the panel's
width and its rows from 4 down, which U-Boot then draws over the whole panel but its top 4 rows, colours on a palette
of 256; and the initramfs's `/splash.bgra.gz` (the frame `s5e/init` writes to `/dev/fb0`) with that picture as BGRA.
Nothing else of `recovery.img` changes: proved as `recovery-whole.sh` proves its swaps, and the panel as U-Boot leaves
it worked out by a copy of U-Boot's BMP decoder and by Pillow's. The U-Boot's source is not in this repository, so it
is a swap, not a build.

On the Xiaomi Pad 5 (A/B, virtual A/B) userdata becomes `linux` as on the Tab S5e (an earlier `linux` behind it,
the dual-boot install's, goes too) and Android goes. The zip runs in TWRP (ArKT-7's, started with `fastboot boot`;
LineageOS's user-build recovery refuses unsigned zips), only with no virtual A/B update waiting to merge
(`/metadata/ota/snapshots` empty), and installs into the ACTIVE slot, the one its recovery runs in
(`ro.boot.slot_suffix`, else `androidboot.slot_suffix`: `NSL`, the other `NOT`). It writes `boot$NSL`: the release's
`boot_b.img` (header v0: the kernel, its DTB and VibeOS's initramfs, which boots the partition named `linux`; the
name stays the SUMS key), zeros up to the last 512 KiB and there the copy of the partition table (`gpt_tail_at`), and
it zeroes `dtbo$NSL`, each read back: ABL lays the slot's dtbo over the boot image's DTB when it holds a DTBO table,
and VibeOS's DTB has no `__symbols__`, so an Android DTBO there stops the start (2026-12-08: slot a with LineageOS's
DTBO fell back to slot b; zeroed, it started). No slot attribute changes: ABL's `set_active` also moves the UFS boot
LUN, which a recovery cannot, and slot b with the LUN on slot a's XBL stopped in fastboot. The other slot, both
`vendor_boot`s, the `vbmeta`s and `super` are on its never-written list with `persistbak`. Before anything is
written, `check` keeps `boot$NSL` and `dtbo$NSL` whole in the recovery's /tmp, and `install` puts them into
`/var/lib/vibeos/install/` (`boot$NSL-before.img`, `dtbo$NSL-before.img`, `boot-dtbo-before.txt`) with
`gpt-before.*`. TWRP keeps a dm-default-key map over an encrypted userdata and mounts an earlier `linux` at /linux,
so `prepare` unmounts both partitions (by major:minor) and takes the map down first (`drop_maps`); the kernel then
takes the new table in the same run. Where it still cannot, the first run stops once the table is written
(`again=1`, "Step 1 of 2 is done (not an error)", without "ERROR"), and the second run, after TWRP's Reboot,
Bootloader and `fastboot boot`, takes `existing`. That run finds the table's copy over 9 blocks of `boot$NSL`; the
first run put `boot$NSL`'s sha from before into that copy's text block (after END: `GST_X`), so `check` zeroes those
blocks in its copy again and keeps it only when the sha matches (else no boot copy, and `boot-dtbo-before.txt` points
to the ROM's boot.img). At the end the zip copies TWRP's log and its own into `/var/lib/vibeos/install/logs-*/`
(`dinstall.sh logs`) and restarts the tablet into VibeOS. The device folder comes from `full-device.sh nabu OUT`
with `FULL_DEBS` (the release folder's `debs/`: hexagonrpcd, qrtr, rmtfs, tqftpserv, qbootctl among them) and
`FULL_BOOT` (`boot_b.img`); `FULL_REMOVE` takes out the restart into LineageOS (`/etc/vibeos/android`, the Android
app's entry), which has no data left. INSTALL-nabu.txt's GOING BACK gives the restore.

The device folder such a zip is built from (`DEV_DIR`) comes from `full-device.sh DEVICE OUT`: the release's device
package as the archive has it (`FULL_DEB`, not built again), the GNSS packages (`GNSS_DEBS`), the boot pieces
(`FULL_BOOT`: `uboot.img` or the S20's `boot.img`, the logos) and an optional overlay (`FULL_OVERLAY`: a root tree of
what the release's phones run and the package lacks, such as newer firmware, unit masks or a newer copy of a file).
A path in both the package and the overlay goes into `/etc/vibeos/zip-divert.list`; at the first boot
`vibeos-zip-divert.service` (`zip/full/`, wanted by and ordered before `vibeos-device-setup.service`) gives each a
local dpkg diversion without a rename, so the setup's `dpkg -i` leaves the overlay's copy in place and writes the
package's beside it as `PATH.vibeos-deb`; `dpkg --verify` stays clean. A later device package that ships the newer
file itself has to remove the diversion in its preinst (`dpkg-divert --local --no-rename --remove PATH`), or its copy
too goes to `.vibeos-deb`. Paths of the package the zip must not have (`FULL_REMOVE`, such as `/etc/vibeos/android`,
the power menu's restart into Android, on an S10e with no Android left) are left out of `payload.tar` and listed in
`/etc/vibeos/zip-remove.list`: their diversion renames, so the package's copy lands at `PATH.vibeos-deb` and `PATH`
stays absent.

`FULL_OVERLAY` may name several trees (space-separated, no path in two; merged, nothing in them writable but by its
owner): the 0.1.8 zips add the repository's `zip/full/ov-018/all` and, on the S10e, `zip/full/ov-018/s10e`.
`FULL_SYSDIVERT` names overlay paths that replace a file of a package the system image has installed, with
`FULL_ROOTFS` (the release's `rootfs.img`): the package's own copy, checked against dpkg's md5 of it, goes to
`/etc/vibeos/zip-divert/PATH`, out of PATH's directory (systemd's xdg-autostart generator starts every file in
`/etc/xdg/autostart`, a `.vibeos-deb` one too), and the list's line "PATH /etc/vibeos/zip-divert/PATH" diverts the
package's later copies there. The 0.1.8 zips divert Vibe's `vibeos.Agent-login.desktop` this way: their entry starts
Vibe at login only while Announce calls is on, in the background (`--background`), so its introduction comes when it
is first opened from the apps, not at the first start; the 0.1.9 vibeos-vibe, which does that itself, has to remove
the diversion in its preinst. They divert vibeos-session's `/usr/lib/udev/rules.d/90-vibeos-internal-storage.rules`
the same way: their copy also lets the session mount an ext4 microSD card by itself, as FAT and exFAT cards already
are (`UDISKS_AUTO=1` for the slot's card, `ATTRS{type}=="SD"`, undoing e2fsprogs' rule for ext2/3/4). The 0.1.9
vibeos-session ships that rule itself, and its preinst has to remove this diversion. With `FULL_ROOTFS` set,
`full-device.sh` refuses an overlay file of a system-image package that `FULL_SYSDIVERT` does not name.
The S10e's `ov-018/s10e` makes a restart that names no reboot mode start BOOT (U-Boot,
VibeOS) instead of RECOVERY, which its device tree's "normal" mode means (the recovery magic, from when U-Boot was in
RECOVERY): `/run/systemd/reboot-param` names `android` from the boot on (tmpfiles.d), and the system-shutdown hook
`vibeos-reboot-boot` names it again where nothing does (the power menu's Restart removes the file through logind's
`SetRebootParameter("")`). No `payload.tar` may have an entry group or others can write but those the published
package has itself: the installer's toybox tar gives a directory that is there already the archive's mode, and an
overlay tree checked out 775 made the 2026-12-06 S10e's and S20's `/`, `/etc` and `/usr` 775.

What the installers never write: `efs`, `sec_efs`, `cpefs`, `radio`, `modem`, `persist`, `modemst1`, `modemst2`,
`fsg`, `fsc` (`NEVER` in `zip/vibeos-lib.sh`), nor any partition but the root's, the boot partitions the device zip
names and, for a new partition, userdata's table entry. They print no IMEI, serial number, MAC or Bluetooth address.

### The Galaxy S10 and S10+ (a test build)

The S10e's one-zip is also the Galaxy S10's (beyond1lte, SM-G973F) and S10+'s (beyond2lte, SM-G975F): the three phones
are one board with different panels, batteries, cameras and accelerometer mountings, and U-Boot carries all three
devicetrees and picks one by the model S-Boot gives it (G970, G973, G975). The zip's check accepts those three codenames
(the S10 5G, beyondx, another board and modem, is refused like every other phone). A first test zip (0.1.8, 2026-12-11)
ran on a tester's S10 on 2026-12-19: display (1440x3040), touch, sound, Wi-Fi, Bluetooth, GPU, the sensors and the modem
came up; auto-rotate was a quarter turn off, the microSD slot missing, the names the S10e's. The S10+ has not run it.

The unified test zip (the 0.2.4 system with `vibeos-device-s10e` 0.1.8+4) carries besides the S10e's pieces:

- `uboot-beyond1lte.img` and `uboot-beyond2lte.img`: the U-Boot of all ten patches of `patches/u-boot-s10e` (0008 adds
  the two devicetrees: the S10e's with the 1440x3040 framebuffer, the S10's and S10+'s battery, the S6E3HA9 panel and
  the cameras off; 0009 the microSD slot, 0010 the thermal trips, both inherited from the S10e's devicetree) in each
  phone's own boot image header (`s10e/make-uboot-img.py`: header and recovery dtbo of that phone's LineageOS recovery
  image, U-Boot as the kernel, a 109-byte ramdisk). The device installer writes the one for `ro.product.device` to BOOT
  (`UBN` in `zip/device-install.sh`); the S10e keeps its own `uboot.img` (6fc361a5, the release's). The power-on logo
  (`up_param`) is left as the phone had it on the S10 and S10+: the S10e's picture is the wrong size for them.
- `vibeos-device-s10e` 0.1.8+4, one package for the three phones, with:
  - the DECON module that reads the panel size from S-Boot's registers in place of the S10e's 1080x2280 (it takes only
    1080x2280 and 1440x3040), and the S6E3HA9 panel module, for both kernels (`s10e/make-s10-device-deb.sh`, from
    linux-beyond0lte's S10 commits, built as external modules against each kernel's build directory). The S10e runs
    this DECON module too;
  - `s10e-model`: which phone it runs on, from the devicetree's first compatible. It gives the S10 and S10+ their own
    accelerometer matrix (the last line of `61-s10e-sensors.rules`, the one place to change it; Samsung's
    `ssp-acc-position` is 7 on the S10e and 4 on the retail S10 and S10+), their own host name and Settings name
    (`s10`, "Galaxy S10"; `s10plus`, "Galaxy S10+": the postinst, never over a name the user gave), and the model the
    modem daemon reports (SM-G973F, SM-G975F; `s10e/exynos-cpd-model.diff`);
  - `s10e-firstboot` mounting the vendor partition as ext4, then EROFS (the S10's LineageOS 23 has EROFS), and naming
    only firmware that is really missing; on the S10 and S10+ it logs once which of their own Wi-Fi, Bluetooth and
    speaker files differ from the S10e's the package carries (the package uses the S10e's for now);
  - the 7.2.15-s10e-3 kernel #thermal1 (#1 with the microSD fixes and the charger's "Not charging"; source:
    linux-beyond0lte's branch `s10e-3-thermal1`), which the S10e ran from 2026-12-08, and `s10e-inform` (a crash comes
    back to VibeOS).

Not on the S10 and S10+, because nothing is known of them yet: the camera, the fingerprint sensor (the S10e's side
key sensor; theirs is ultrasonic), the always-on display (the S10e's panel driver does it), and the cutout and corner
file for the shell.

Making it: U-Boot with `s10e/build-uboot.sh` (the release's pins) from `patches/u-boot-s10e`: 0001-0007, 0009 and 0010
for the S10e's (`make-uboot-img.py --into` 0.1.8's `uboot.img` gives 6fc361a5), all ten for the S10's and S10+'s boot
images (`make-uboot-img.py` with each phone's LineageOS recovery image); the device package (the recipe takes the
archive's package, `make-s10-device-deb.sh` with the two modules per kernel, then the files above from
`build-device.sh`'s S10e section); then the S10e's steps above with `FULL_BOOT` holding the two extra images. The tests:
`test/s10-family-test.sh [DEB]` (the model logic against fake devicetrees, a fake vendor partition and a fake root; with
a built package, its files and postinst), `test/inform-test.sh`, the sleep daemon's, and `ZT_MODEL=beyond1lte
ZT_UBOOT=uboot-beyond1lte.img test/zip-test.sh ZIP full fresh -- s10e` (and `beyond2lte`), which runs the zip as that
phone's recovery would, on the S10e's partition table (theirs are not known here).

### The Galaxy S10e's GNSS on 7.2.15-s10e-3 (vibeos-device-s10e 0.1.8+2)

The S10e's GPS needs the sensor hub module with the GNSS engine as `/dev/bcm4775-gnss` (linux-beyond0lte's commit
"iio: common: bcm4775_shub: the GNSS engine as /dev/bcm4775-gnss"): the relay of `vibeos-gnss` opens it, and
without it there is no NMEA, so GeoClue has no position. 7.2.15-s10e-2's module has it (build-device.sh's
`S10E_SHUB`, since 0.1.5). The device packages 0.1.7+1 to 0.1.8+1 made 7.2.15-s10e-3 the kernel U-Boot boots, but
carry that kernel's own hub module, built without the commit, so an S10e installed from them has had no GPS. They
were made from the archive's previous package (the 7.2.15-s10e-3 Image and modules added), not by build-device.sh,
which still makes the 7.2.15-s10e-2 one; so is 0.1.8+2. `s10e/make-s10e-gnss-deb.sh BASE.deb SHUB.ko OUT.deb`
takes the archive's 0.1.8+1 and replaces only 7.2.15-s10e-3's `bcm4775-shub.ko.zst`, then runs depmod for that
kernel and changes the version. It checks the module and the base by sha, and checks that nothing else changed:
the other files, the modes, the owners and the scripts are the base's.

`SHUB.ko` is that kernel's hub driver (k-s10e s10e-3-017 at ba238b7b8d1a) with the GNSS commit and "remove()
disables the idle work, not only cancels it", built in k-s10e's `build-s10e-3`. That is the build of the package's
Image, so the module has its config, `Module.symvers` and paths. It is built as a single target, together with
`industrialio-triggered-buffer.ko` (modpost of single targets sees only vmlinux and the modules it builds), in
overlays of the tree and the build folder at the same paths, then stripped with `llvm-strip --strip-debug` and
compressed with `zstd -q`, as `modules_install` does. Built that way from the unchanged source, the package's own
module comes out byte for byte (98881556). The GNSS one's vermagic is `7.2.15-s10e-3 SMP preempt mod_unload
modversions aarch64`, and its 130 symbol CRCs are those of the build's `Module.symvers`. On the S10e it loads in
place of the old one (`rmmod`, `modprobe`, with `iio-sensor-proxy` stopped), and the sensors work as before.

With the device alone, the GPS works until the S10e's first sleep. `s10e-minimal off` unbinds the hub for it, and the
relay and gpsd go with `/dev/bcm4775-gnss`. Before `vibeos-gnss` 1:0.1.6+4, nothing started them again: a client
connected across the sleep had no NMEA after the wake. With 1:0.1.6+4, `gnss-sleep after` queues gpsd's start, which
waits for the device that `s10e-minimal on` brings back. On the S10e (12-17), NMEA reached the same client 3.9 s after
the wake. An S10e zip with this device package needs that `vibeos-gnss` in `GNSS_DEBS`.

### Porting the one-zip install to another device

A checklist for adding a device to `build-zips.sh full`; the Galaxy S10e and S20 FE are the worked examples.

1. **The device folder** (`full-device.sh DEVICE OUT`, then `build-zips.sh full DEVICE` with `DEV_DIR=OUT`):
   `FULL_DEB` is the archive's `vibeos-device-DEVICE` package, whose version must be the system image's release;
   `FULL_BOOT` holds the boot pieces (what goes into the boot partition: a U-Boot image, or a boot image with U-Boot
   and the kernel; the power-on logos where the device has a logo partition); `FULL_OVERLAY` (optional) is a root
   tree of files the device needs that its package lacks or has older copies of, diverted at the first boot as
   described above (better: fix the package); `FULL_REMOVE` (optional) lists package paths that make no sense once
   Android is gone; `GNSS_DEBS` (optional) adds GNSS packages that are not in the device package. `full-device.sh`
   refuses forbidden names and home paths; scrub the result as "Before a release's images" says.
2. **The codename check**: `dev_files` in `build-zips.sh` sets the device's `NAME`, `CODES` and `ASSERT`, the
   updater-script's `assert` on `ro.product.device` / `ro.build.product` (every codename LineageOS uses for it), and
   the device installer's `check` makes the same test. Add the device to the `full` device lists in `build-zips.sh`
   and `test/zip-test.sh`.
3. **The root partition**: `zip/system-install.sh` sets per codename the kinds of install the device can boot
   (`KINDS`) and the name of VibeOS's partition (`PNAME`, `linux` unless set). The name must be the one the device's
   boot looks for: U-Boot's `root=PARTLABEL=...` bootargs, or the initramfs built into the kernel. `auto` makes
   userdata that partition up to the disk's last usable block, so userdata has to be the last partition of its disk
   (or followed only by an earlier VibeOS partition); the GPT tool (`src/s10e-part.c`, `vibeos-part` in the zip)
   checks the whole table first and refuses anything else before a byte is written. It also reads the table back
   from the storage itself after `apply`, `whole` and `nest` (BLKFLSBUF and O_DIRECT, past the page cache), before
   the kernel is told: storage whose first sectors ignore the write (the Tab S5e's eMMC kept its old primary table,
   2026-12-08, while the write said it was done) gets the backup half put back and exit 4, the table as it was;
   a primary that is neither table, or a backup that cannot be put back, exit 5. `test/part-test.sh` runs both with
   `src/s10e-part-test` (`-DTEST_DROP_PRIMARY`: its image file ignores the writes `VP_TEST_DROP` names), and with
   `PT_LOOP=1` on loop devices of 512- and 4096-byte sectors.
4. **The boot piece**: the device installer's `boot` step writes it to the device's boot partition (the rest of that
   partition zeros) and the logos to its logo partition. The recovery partition is never written: LineageOS's
   recovery stays the way to install again or to go back. A device whose recovery lives inside boot (A/B, no
   recovery partition) has no such partition to keep: decide how the install keeps a way back before porting it.
5. **The never-written list**: `NEVER` in `zip/vibeos-lib.sh`; `guard` refuses to write a partition by any of those
   names. Add the new SoC's per-unit partitions by their by-name names (modem NV and its backups, calibration,
   persist, keystores, the bootloader's pieces). Per-unit data (modem NV, MAC and Bluetooth addresses, calibration)
   is read from the phone itself at install or first boot, read only, and never bundled from another unit.
6. **Recovery's memory**: recovery has no swap and nothing it may kill, so running out of memory panics the kernel
   in the middle of the write. Writing the root through the page cache did that on an S10e (5.5 GB), flushed after
   every part or not; the parts now go from the package to the device with O_DIRECT (`write N`; cached, with the
   dirty pages capped and dropped after each part, only on the POCO and the Tab S5e in their LineageOS 22.2
   recoveries, whose dd has no O_DIRECT; the S10e's and S20 FE's zips stop in such a recovery). The S10e's adb
   sideload also keeps every byte it serves in memory (`minadbd` grew to 4.5 GB), so the whole zip, compressed, has
   to fit in memory beside everything else: keep it deflated, and small. The root's device
   must take O_DIRECT in whole 4 KiB blocks at 4 KiB offsets (a partition, or a root at a 4 KiB-aligned place in
   one; never a loop device, which writes through the partition's page cache again). On the first hardware
   install read the `vibeos ... mem MiB` lines (in `/tmp/vibeos-mem.log`, or after a panic in
   `/sys/fs/pstore/pmsg-ramoops-0`): MemAvailable has to stay up through every part. The sandbox cannot show any of
   this: it runs recovery's programs under qemu-user on the desk's kernel and memory, with a `/proc/sys/vm` of its
   own.
7. **The sandbox** (`test/zip-test.sh ZIP full PRE -- DEVICE`) needs the device's partition table: a sparse test
   disk made with `test/gpt-model.py` from a copy of the LUN's first sectors (only the protective MBR, the GPT
   header and its entries are copied, the GUIDs are replaced, no partition's contents), then in `zip-test.sh` the
   numbers of the never-written partitions (`EFSN`), the logo, boot, recovery, misc, metadata and userdata
   partitions, the one a dual-boot install made (`PNEW`), `PNAME`, the by-name list (`BYN`) and a `getprop` stub
   that answers the codename. Run the cases `fresh` (with `FAGAIN=1`), `existing`, `wholed` and `fresh` with
   `HELD=1`, then `test/setup-test.sh` on the device folder for the first boot's setup.
8. **The hardware test**, on a phone with an unlocked bootloader and LineageOS recovery, battery at 20 % or more,
   everything on it copied off first (the install erases it) and, kept private, a copy of its per-unit partitions:
   sideload the zip; read `/tmp/recovery.log` and `/tmp/vibeos-mem.log` (the vm line, the write path line, each
   part read back right, MemAvailable steady, no error); first boot: the setup runs and restarts once, `dpkg --verify` is clean, `dpkg-divert --list` shows the
   zip's diversions; the device's hardware works as its device zip's does (modem, Wi-Fi, Bluetooth, audio, camera,
   GNSS); VibeOS's partition runs to the disk's end and the per-unit partitions are unchanged; the boot menu's
   entries, and nothing offers to start Android; the recovery key combination still starts LineageOS's recovery,
   installing the zip again works, and the way back to Android (the maker's firmware, then LineageOS) is written in
   the device's INSTALL text.

## How to build the one-zip installers

A one-zip installer, `vibeos-VERSION-DEVICE.zip`, is the system zip and one phone's device zip in a single file. It
asks nothing and puts VibeOS on the whole phone ("The one-zip install" above says what it does on each phone).
`build-zips.sh full` makes it for the Galaxy S10e (`s10e`), the Galaxy S20 FE (`s20`) and the POCO X3 NFC (`poco`).
The steps below use a release's own pieces: its system image and device packages, as published, are not built again.
None of the steps needs a phone.

### 1. The build machine

Debian 13 or later on amd64 (the 0.1.8 zips were built on Debian 13), and these packages:

```sh
sudo apt install zip unzip python3 e2fsprogs mtools zstd xz-utils kmod \
    gcc-aarch64-linux-gnu libc6-dev-arm64-cross make
# for the tests in step 5, besides: qemu-user-binfmt (or qemu-user-static), fdisk, util-linux, dmsetup, cpio
```

Disk space: the system image (`rootfs.img`) is about 5 GB. `build-zips.sh` splits it into its 1 GiB parts in a work
folder and then zips them, so keep about 10 GB free in `VIBEOS_OUT` besides the inputs. A one-zip is 2 to 3 GB.

Then the settings and the two programs the zip carries:

```sh
cp image/local.conf.example image/local.conf   # set VIBEOS_OUT: where builds, work files and logs go
. image/local.conf; mkdir -p "$VIBEOS_OUT/system" "$VIBEOS_OUT/tmp"
image/get-update-binary.sh lineage-22.2-20261102-nightly-surya-signed.zip   # LineageOS's updater
make -C image/src s10e-part                    # the GPT tool, vibeos-part in the zip
```

`get-update-binary.sh` takes the updater out of a LineageOS build zip, because it is LineageOS's and not in this
repository. The release's zips carry the one from the LineageOS build named above (sha256 `3748b295…`), and
`build-zips.sh` says when yours is another (`STRICT=1` refuses it). Built with Debian 13's
`gcc-aarch64-linux-gnu` (14.2.0-19), `vibeos-part` comes out as the release's binary (`4732c599…`, the one that
reads the table back; the source before it gives `0809e754…`).

### 2. The inputs

- **The system image**, `$VIBEOS_OUT/system/rootfs.img` (`SYS_DIR` names another folder). Either build it ("The
  system zip" below), or take the release's from its system zip, whose parts joined in order are the image:

  ```sh
  Z=vibeos-system-0.1.8-arm64.zip
  n=$(unzip -p "$Z" vibeos-sums.txt | awk '$1 == "chunks" { print $2 }')
  i=0; while [ $i -lt "$n" ]; do unzip -p "$Z" rootfs.img.$i; i=$((i + 1)); done > "$VIBEOS_OUT/system/rootfs.img"
  unzip -p "$Z" vibeos-sums.txt | awk '$1 == "rootfs"'      # its size and sha256 ...
  sha256sum "$VIBEOS_OUT/system/rootfs.img"                 # ... must be these
  ```

  The zip gets its version from the image (`/etc/vibeos/system-image`), and the device package has to be the same
  release.
- **The device package** (S10e, S20 FE): the release's `vibeos-device-s10e` or `vibeos-device-s20` `.deb`, exactly
  as the archive has it. With the vibeos.top archive set up as "Install with apt" in docs/building.md says, run
  `apt-get download vibeos-device-s10e=0.1.8`.
- **The GNSS packages** (optional; the 0.1.8 zips carry them): a folder with `vibeos-gnss_*.deb` and
  `vibeos-gnss-box-DEVICE_*.deb`, as the release's zips have them in `debs/`.
- **The boot pieces** (S10e, S20 FE): a folder with `uboot.img` (S10e: U-Boot for BOOT) or `boot.img` (S20 FE:
  `s20/make-boot.sh`'s boot image), plus `s10e-logo` and `boot-logo/logo.jpg`, `svb_orange.jpg` and
  `booting_warning.jpg`. That phone's device zip of the release carries all of them.
- **The POCO X3 NFC's device folder**: the release's, as `build-device.sh poco` made it. It holds `payload.tar`,
  `debs/`, `boot/` (`esp.img`, `boot.img`, `dtbo.img`, `vbmeta.img`, `oldrecovery.sum`) and `SHA256SUMS`, which
  `full-device.sh` checks first. The release's POCO device zip holds the same files; `oldrecovery.sum` is the
  `oldrecovery` line of its `device-sums.txt`.
- **A newer POCO kernel** (optional): a `linux-image-7.2.15-surya` `.deb` of the same release and module vermagic
  as the folder's kernel, built with `make bindeb-pkg LOCALVERSION=-surya`. Set `KBUILD_BUILD_USER` and
  `KBUILD_BUILD_HOST` too (the 0.1.8 kernels say `user@vibe`). Otherwise the kernel's banner names your machine's
  user and host, and `poco-kernel.py` refuses it. `poco-kernel.py` puts the kernel into a copy of the folder
  (step 3).
- **The overlays**: `zip/full/ov-018/all` goes into every one-zip of 0.1.8, and `zip/full/ov-018/s10e` into the
  S10e's. The tree `all` replaces two files of system-image packages, so `FULL_SYSDIVERT` must name both: Vibe's
  login entry, and vibeos-session's `90-vibeos-internal-storage.rules` with the rule that mounts an ext4 microSD
  card.
  `full-device.sh` refuses an overlay file of a system-image package that `FULL_SYSDIVERT` leaves out, as long as
  `FULL_ROOTFS` is set, so set it whenever there is an overlay. The release's zips also had overlays of fixes that
  were made after their device packages were published. Those overlays are not in this repository, so a zip built
  without them carries the device packages as published.

### 3. The device folder, then the zip

From `image/`, with `O` the `VIBEOS_OUT` of `local.conf`, and the inputs of step 2 in `in/`:

```sh
O=/srv/vibeos-out; export TMPDIR=$O/tmp
ALL=zip/full/ov-018/all
SYSD="/etc/xdg/autostart/vibeos.Agent-login.desktop /usr/lib/udev/rules.d/90-vibeos-internal-storage.rules"

# Galaxy S10e: Android's restart entry left out, as Android is gone
FULL_DEB=in/vibeos-device-s10e_0.1.8_arm64.deb GNSS_DEBS=in/gnss FULL_BOOT=in/boot-s10e \
FULL_OVERLAY="$ALL zip/full/ov-018/s10e" FULL_REMOVE=/etc/vibeos/android \
FULL_SYSDIVERT="$SYSD" FULL_ROOTFS=$O/system/rootfs.img sh full-device.sh s10e "$O/full-s10e"
DEV_DIR=$O/full-s10e ./build-zips.sh full s10e         # -> $O/full/vibeos-0.1.8-s10e.zip

# Galaxy S20 FE
FULL_DEB=in/vibeos-device-s20_0.1.8_arm64.deb GNSS_DEBS=in/gnss FULL_BOOT=in/boot-s20 \
FULL_OVERLAY="$ALL" FULL_SYSDIVERT="$SYSD" FULL_ROOTFS=$O/system/rootfs.img sh full-device.sh s20 "$O/full-s20"
DEV_DIR=$O/full-s20 ./build-zips.sh full s20           # -> $O/full/vibeos-0.1.8-s20.zip

# POCO X3 NFC (first, optionally, a newer kernel into a copy of the release's folder)
python3 -I poco-kernel.py in/poco linux-image-7.2.15-surya_7.2.15-24surya_arm64.deb 0.1.8+1 "$O/poco-k24"
FULL_SRC=$O/poco-k24 FULL_OVERLAY="$ALL" FULL_SYSDIVERT="$SYSD" FULL_ROOTFS=$O/system/rootfs.img \
    sh full-device.sh poco "$O/full-poco"
DEV_DIR=$O/full-poco ./build-zips.sh full poco         # -> $O/full/vibeos-0.1.8-poco.zip
```

`full-device.sh` refuses an output folder that exists, and `build-zips.sh` a zip that exists: move the old one aside
first. `full-device.sh` refuses, in what it adds, names no image may carry (`FORBID`) and this machine's home
paths.

`poco-kernel.py` swaps the kernel and nothing else:
- the modules and device trees in `vibeos-device-poco` (given the version you name) and in `payload.tar`;
- the kernel, device trees and the initrd's modules in `boot/esp.img`, whose free clusters it also zeroes. The
  release's ESP still held earlier kernels there.

Each step is first proved on the release's folder itself: rebuilt with its own kernel, the folder gives its own
bytes back. Two runs give the same bytes. On the POCO the kernel's modules belong to `vibeos-device-poco`, not to a
kernel package.

### 4. What comes out

`build-zips.sh full DEVICE` writes `vibeos-VERSION-DEVICE.zip` to `$VIBEOS_OUT/full` (`FULL_DIR` names another
folder), checks every part of the root in it as the installer will unzip it (`zip-parts.py`), and prints its sha256.
The zip holds:
- LineageOS's updater with one updater-script for both halves;
- the system installer (`install.sh`, `vibeos-lib.sh`, `vibeos-part`) and the parts of the root (`rootfs.img.0`,
  `.1`, ...) with their sums (`vibeos-sums.txt`);
- the device installer (`dinstall.sh`) with `payload.tar`, `debs/`, the boot pieces and their sums
  (`device-sums.txt`).

A release publishes each zip beside a `SHA256SUMS` (`sha256sum vibeos-*.zip > SHA256SUMS` in that folder) and an
`INSTALL-DEVICE.txt` for each phone, written for the release. That text gives the zip's size and sha256, the phone
and its codenames, what the install erases and what it keeps, how to start LineageOS recovery and sideload, how to
start the boot menu and recovery afterwards, and the way back to Android. On the POCO the way back is the partition
table `gpt-before.bin` the install kept.

### The recovery each one-zip needs

The installers write and read back with O_DIRECT (toybox `dd iflag=direct`, `oflag=direct`). toybox has the flag
from 0.8.12: LineageOS 23's recovery has it, and 22.2's (0.8.11) does not.

| Phone | Recovery | Installed on hardware with | Without O_DIRECT in recovery's dd |
|---|---|---|---|
| Galaxy S10e | LineageOS 23 or newer | 23.2 | stops at its first step, nothing changed |
| Galaxy S20 FE | LineageOS 23 or newer | 24.0 | stops at its first step, nothing changed |
| POCO X3 NFC | LineageOS 22.2-20261102 (its dtbo and vbmeta too), or newer | not yet (sandbox: 22.2) | writes through the page cache (22.2 is its own) |
| Galaxy Tab S5e Wi-Fi | LineageOS 22.2 or newer (the zip puts 22.2-20261021's in RECOVERY) | not yet (sandbox: 22.2) | writes through the page cache (22.2 is its own) |
| Xiaomi Pad 5 | TWRP (ArKT-7's V4 for Linux, `fastboot boot`; LineageOS's user-build recovery refuses unsigned zips) | yes, 2026-12-08 (TWRP) | writes through the page cache |

The S10e's and S20 FE's check step (`device-install.sh check`, the one-zip's first) probes first, read only: one
4 KiB read of BOOT with `iflag=direct` into `/dev/null` (`dio_check` in `vibeos-lib.sh`; never `oflag=direct` on
`/dev/null`, which a kernel may refuse with EINVAL). Without the flag they stop there with "This recovery is too
old for this zip: use a LineageOS 23 or newer recovery. Nothing was changed." Their write path stays the one their
phones proved; they have no other. Before this check, LineageOS 22.2's recovery let them re-partition the phone and
then fail at the first part.

The POCO's and the Tab S5e's own recoveries are 22.2, the Xiaomi Pad 5's 22.1 (`DIO_CACHED=1` in their `install.sh`
and `dinstall.sh`). There
the root's parts and the POCO's ESP (the Tab S5e's RECOVERY, and the copy of the partition table at its end) go
through the partition's page cache: written out with `fsync` (the storage's write cache too), the dirty
pages capped at 64 MiB from `prepare` on, the partition's pages dropped (`blockdev --flushbufs`) before each read
back, so the read back comes from the storage, and every clean cache dropped after each part. The memory log's
write path line says "written cached: this recovery's dd has no O_DIRECT". The sandbox shows a part's 1 GiB going
through the cache and dropped again after it; what that costs a 6 GB POCO's or a Tab S5e's (4 or 6 GB) recovery
only hardware shows (its `vibeos ... mem MiB` lines).

### 5. Tests

- **The S10e and S20 FE**: `test/zip-test.sh ZIP full PRE -- s10e|s20`, as a user who may `sudo -n`. It runs the
  zip in a chroot of LineageOS recovery's own ramdisk (qemu-user), on a loop disk with that phone's partition
  table. `PRE` is `fresh`, `existing` or `wholed`, then `fresh` again with `HELD=1` and with `FAGAIN=1`. `ZT_ID=NAME
  ZT_REC=rpoco EXPECT=old` runs `fresh` in a LineageOS 22.2 recovery (the POCO's ramdisk; its dd has no O_DIRECT):
  the zip must stop at its check with nothing changed. `ZT_REC=r-s20-los24` runs a case in the S20 FE's own
  LineageOS 24 recovery (`nura/test/recovery-chroot.py` unpacks a recovery.img; an lz4 ramdisk needs `lz4`).
- **The Tab S5e**: `ZT_ID=NAME ZT_REC=r-s5e-los22base test/zip-test.sh ZIP full fresh|wholed|r3stuck -- s5e`
  (`fresh` also with `FAGAIN=1` and with `S5E_REC_BEFORE`): the same, in the Tab S5e's own LineageOS 22.2 recovery
  (recovery.img's 4-34 MiB), on a disk with the SM-T720's partition table (`test/gpt-s5e.py`).
- **The Xiaomi Pad 5**: `ZT_ID=NAME ZT_REC=r-nabu-los221 test/zip-test.sh ZIP full fresh|existing -- nabu`, also with
  `ZT_SLOT=_b`, `HELD=1` and `FAGAIN=1`: the same, in its own LineageOS 22.1 recovery (the vendor ramdisk of its
  `vendor_boot.img`, which `nura/test/recovery-chroot.py` unpacks too), on its sda and a disk with its other LUNs'
  partitions (`test/gpt-nabu.py`, 4096-byte sectors).
- **The POCO**: `sudo unshare -m --propagation private bash test/zip-test-poco.sh ZIP full CASE`, with `POCO_LOS`
  naming a folder with LineageOS 22.2-20261102's `dtbo.img` and `vbmeta.img`. `CASE` is `stock`, `existing`,
  `again`, `rc3`, `abort` or `refused`.
- **The first boot**: `sudo test/setup-test.sh DEVICE DEVDIR` runs the device folder's first-boot setup on a copy of
  the system image.

"Tests" below says what each harness checks and which recovery and partition table copies it needs. Run one
harness at a time, since they share loop devices and mounts; only `zip-test.sh` can give a run its own copies
(`ZT_ID`). The sandbox cannot show recovery's memory, so the first install on hardware is the last test ("Porting
the one-zip install to another device", step 8).

### 6. Recovery's memory, and why the parts are streamed

Recovery runs with no swap, and nothing in it may be killed, so running out of memory panics its kernel in the
middle of the write. Two things did that on a Galaxy S10e (5.5 GB):

- writing the root through the page cache, via loop devices over the root;
- adb sideload's `minadbd`, which keeps every byte it has served in memory (4.5 GB of a 5.2 GB stored zip).

So the zips work like this:

- The root is cut into parts of 1 GiB (`CHUNK_MB`; LineageOS's updater also cannot extract an entry of 4 GiB or
  more).
- The parts are deflated, so the zip is a fraction of the root's size, and the root's free space costs nothing.
- Each part goes straight from the package into the root's partition: recovery's `unzip -p` into `dd` with
  O_DIRECT, so nothing is held in the page cache and no loop device is used. Only the POCO and the Tab S5e in their
  LineageOS 22.2 recoveries, whose toybox `dd` has no `direct` flag, write through the page cache instead, with
  `fsync`.
- Each part is read back the same way against its sum (without O_DIRECT: after `blockdev --flushbufs` has dropped
  the device's cached pages, so it is read from the storage).
- After each part, the clean page cache is dropped. Dirty pages are capped from the start.

A new zip should stay deflated and small. On the first hardware install read `/tmp/vibeos-mem.log` in recovery
(after a panic, `/sys/fs/pstore/pmsg-ramoops-0`): MemAvailable has to hold steady through every part.

### 7. Adding a device

"Porting the one-zip install to another device" above is the checklist:
- the device folder (`full-device.sh`);
- the codename checks in `build-zips.sh` and `test/zip-test.sh`;
- the partition VibeOS takes and the name its boot looks for (`zip/system-install.sh`);
- the boot piece;
- the partitions that are never written (`NEVER` in `zip/vibeos-lib.sh`);
- recovery's memory;
- a sandbox model of its partition table (`test/gpt-model.py`);
- the hardware test.

Add the device to the `full` lists of `build-zips.sh` (`dev_files` gives its name, codenames, boot pieces and the
updater-script's last lines) and `full-device.sh`. Write its `INSTALL-DEVICE.txt`, with the way back, before the zip
goes public.

## Setting up

```sh
cp image/local.conf.example image/local.conf      # then fill it in
image/get-update-binary.sh lineage-22.2-…-signed.zip
make -C image/src s10e-part                         # gcc-aarch64-linux-gnu, libc6-dev-arm64-cross
```

The 0.1.3 zips carry the `update-binary` of `lineage-22.2-20261102-nightly-surya-signed.zip` (sha256
`3748b295…`). Another LineageOS 22 build's should do the same, but only that one is tested: `build-zips.sh` says
when it is another, and `STRICT=1` refuses it. Built on Debian 13 with its `gcc-aarch64-linux-gnu` (14.2),
`src/s10e-part` comes out byte for byte the 0.1.3 zips' binary.

## The system zip

```sh
sudo image/build-system.sh WORK.img                 # WORK.img: a copy of the base image
cp WORK.img "$VIBEOS_OUT/system/rootfs.img"
image/build-zips.sh system                          # -> $VIBEOS_OUT/system/vibeos-system-0.1.3-arm64.zip
```

`build-system.sh` installs VibeOS's packages (`VDEBS`: `dpkg-buildpackage` of this repository, version `1:SV`; or
the release's point updates as the archive publishes them, `1:SV+N`, one version of each package, for an image that
is the release as a new install from the archive has it on the day: the 0.1.8 system zip of 2026-12-09, whose
`/etc/vibeos/system-image` still says `VERSION=1:0.1.8`, its `added.txt` the updates), mutter with
`patches/mutter` (`MUTTER`), the speech packages (`SPEECH`: `tools/vibeos-dictate-speech/build-debs.sh`) and GNOME
Shell mobile with `patches/gnome-shell` (`MOBILE_DEB`, the `vibeos-mobile-shell` package of `build-mobile-deb.sh`, from
0.1.8; `MOBILE`, `build-mobile.sh`'s tar, before) in an arm64 chroot (qemu-user), removes GNOME Settings, Showtime,
the GNOME apps in `kit/ourapps-remove` and GNOME's file previewer (`gnome-sushi`, which since 51 brings LibreOffice's
core and a LibreOffice icon with no LibreOffice app) with what it alone kept, then what a phone never uses
(`kit/slim-remove`: vim, printing, GNOME's wallpapers, fwupd, exim4, GNOME's sharing, ImageMagick and libraries
nothing needs; exactly those, purged), sets the home screen from `kit/`, and checks, labels (`vibeos`) and shrinks the
image, its free blocks punched to holes (`e2fsck -E discard`: zeros in the zip instead of what the build deleted). Its
`/etc/dpkg/dpkg.cfg.d/vibeos-slim` (`rootfs/vibeos-slim.dpkg.cfg`) makes dpkg leave out the files a phone never
reads, in the image and in every package installed later: other languages' translations and IBus emoji names (VibeOS's
ten languages stay), the documentation but each package's licences, and Mesa's Vulkan drivers for GPUs no VibeOS
device has. `dpkg-slim.py prune` takes the base's own copies of them out; `dpkg --verify` lists those files as
missing, and `dpkg-slim.py verify` drops those lines wherever a check reads it. The apps from Software (Navi from 0.3.0, OBD2, Car, Podcasts, Getit and Racer: `FROM_SOFTWARE`) stay out
of it even when `VDEBS` has them: a phone installs them from Software. It refuses any development version, a relaxed version pin on a VibeOS library, and any package or
file named in `FORBID`. The third-party icon packs and parallax sets the 0.1.3 zip carries (`ART`) are not in this
repository; left unset, the image has VibeOS's own icons and the NASA solar-system wallpaper only. `SYSDIVERT=DIR`
puts newer copies of packaged files into the image the way a one-zip's first boot does (`vibeos-zip-divert`): a local
dpkg diversion of each, no rename, the package's copy in `/etc/vibeos/zip-divert/PATH`, the tree's at `PATH`. The
0.1.8 system zip takes `zip/full/ov-018/all`, as the one-zips: Vibe's login entry (Vibe starts at login only with
"Announce calls" on, in the background) and the ext4 microSD rule.

`build-zips.sh` from this tree gives the system zip and the S10e zip on Releases byte for byte (the same sha256) from
their rootfs.img and device folders: the zip stores fixed timestamps and, with its own `umask 022`, the same modes.

### Building the system image from sources

The whole system image can be built from the Debian and Mobian archives, the mobile shell project's git tag and
this repository, on any PC with an arm64 qemu-user (or on an arm64 machine). Nothing of a phone goes in: the base is
made with `mmdebstrap`, mutter and GNOME Shell mobile are compiled in an arm64 build chroot.

```sh
O=$VIBEOS_OUT
sudo image/build-base.sh "$O/base.img"           # Debian sid + Mobian staging: GNOME, the phone base, the user
sudo image/build-chroot.sh "$O/work/build-chroot" # the arm64 build chroot: mutter's and gnome-shell's build-deps
sudo image/build-mutter.sh "$O/mutter"           # MUTTER: Debian's mutter 51.0-3 + patches/mutter = 51.0-3+gp1
sudo image/build-mobile.sh "$O/gnome-mobile.tar" # MOBILE: mutter-mobile + gnome-shell-mobile 51.1.mobile.22 + patches
# VDEBS: this repository's packages (dpkg-buildpackage -b -uc -us, see "Build from source" in docs/building.md),
# SPEECH: tools/vibeos-dictate-speech/build-debs.sh "$O/speech"
mkdir -p "$O/system" && cp --sparse=always "$O/base.img" "$O/system/rootfs.img"
sudo env MUTTER="$O/mutter" MOBILE="$O/gnome-mobile.tar" image/build-system.sh "$O/system/rootfs.img"
image/build-zips.sh system                       # -> $O/system/vibeos-system-0.1.3-arm64.zip
```

`build-mutter.sh` and `build-mobile.sh` can run at the same time (`JOBS=4` each); both use the one build chroot,
each with its own mounts. Times on an 8-core PC under qemu-user, with the two builds side by side: base 1 h, build
chroot 20 min, mutter 3 h (it compiles mutter's tests too, but does not run them), GNOME Shell mobile 2 h,
`build-system.sh` 20 min, `build-zips.sh system` 10 min. Disk: about 25 GB in `$O`.

Needs, on a Debian 13 host: `mmdebstrap`, `qemu-user-static` (or `qemu-user` with its binfmt), `debian-archive-keyring`,
`gpg`, `git`, `patch`, `e2fsprogs`, `python3`, root and the network. Settings (`local.conf.example`):
`SNAPSHOT` builds Debian as snapshot.debian.org had it at that time (Mobian has no snapshots: its four packages come
as they are today); `DEBIAN_MIRROR`, `MOBIAN_MIRROR`; `BASE_TZ` and `BASE_LANG` (the release's: Europe/Berlin,
en_GB.UTF-8); `JOBS`; `BUILD_CHROOT`.

- **The package set** (`base/packages`): the 0.1.3 base's own choice (`apt-mark showmanual` of the S10e clean
  image, less what Debian's required and important priorities bring anyway, less the S10e's device packages): GNOME
  core, Mobian's phone base, ModemManager, libcamera, iio-sensor-proxy, feedbackd, and the typelibs GNOME Shell
  mobile and VibeOS's apps load. `base/overlay/etc/apt/preferences.d/no-phosh` keeps Phosh, phoc, squeekboard and
  Debian's mobile shell packages out, as in the release.
- **Set by `build-base.sh`**: the user `user` (uid 1000, password 147147, groups sudo audio video render input plugdev
  netdev bluetooth dialout feedbackd), GDM's automatic login, host name vibeos, `LABEL=vibeos` in fstab, the time
  zone and language, graphical.target, SSH off and no host keys, an empty machine-id, `/etc/vibeos/base`. It checks
  that apt and dpkg are consistent and that nothing of the build machine (its name, its DNS search domain and name
  servers, the build paths) is in the image.
- **Not as in the 0.1.3 image**: Debian's own ModemManager, libcamera and WebKitGTK. The release holds builds of
  ours (`+surya3`, `+surya20`, `+neo1`) that came with the S10e base; their patches, the source they apply to and how
  to rebuild them are in [`patches/`](../patches/README.md); `HOLD_DEBS=DIR` installs and holds such builds
  instead. From 0.1.7 `build-system.sh` puts WebKitGTK `+neo6` (`WEBKIT=DIR`) over the base's `+neo1` and lifts its
  hold: the archive carries VibeOS's WebKitGTK, and `vibeos-archive-keyring`'s apt pin
  (`/etc/apt/preferences.d/vibeos-builds.pref`) keeps it over Debian's, so its next build comes as an update. The boot splash is Debian's default (a device package sets its own). And the versions: Debian sid moves, so a build today is newer than 0.1.3's of 11-17.
- **What `build-system.sh` removes from either base**: systemd-resolved's copy of the build machine's resolv.conf,
  ssl-cert's snakeoil key and certificate (every device makes its own on the first boot, `vibeos-ssl-cert`), and the
  build machine's name in exim4's settings.
- **SSH is off in every system image** (from 0.1.7, checked by `build-system.sh`): `ssh.service` and `ssh.socket` are
  disabled whatever the base had, and there are no host keys (each device makes its own: `vibeos-ssh-keygen` on the
  first boot). Settings > Network and internet > SSH turns it on, after the screen lock's PIN or pattern (with Swipe,
  at once, as an install). An upgrade by apt keeps each device's own state: openssh-server's scripts keep a disabled
  `ssh.service` disabled and an enabled one enabled, and no VibeOS package's script touches it. A system zip writes a
  new root, so it is a new install (SSH off).

How close it comes, checked on 2026-11-22 with `test/compare-rootfs.sh` against the 0.1.3 rootfs.img:

- the base has the 0.1.3 base's package set: the same 160 manually installed packages; the rest differs by sid's
  newer versions and four library transitions
- the system image's `/etc` differs in the three items above, the boot splash, the S10e builds held in 0.1.3 and
  what sid changed
- mutter 51.0-3+gp1 has the release's file lists, dependencies and exported symbols, and all but its six ELF files
  are the release's byte for byte; two builds of it gave the same debs byte for byte
- `/opt/gnome-mobile` has the release's file list, `DT_NEEDED` and exported symbols, and GNOME Shell's JavaScript is
  the same but for one comment

The zips pass `test/zip-test.sh` (S10e new partition, S5e image file), every device package installs on the image
(`test/setup-test.sh`), and `test/qemu-boot.sh` boots it on qemu's virt machine up to GDM's automatic login into the
vibeos session (GNOME Shell mobile from `/opt`, the home screen drawing). The image without `ART` passes the same
tests. From the S10e clean r7 base, `build-system.sh` still makes the 0.1.3 image: the same packages and `/opt`, and
an `/etc` that differs only in the three items above.

## Device zips

**A phone Nura has a build for**, whichever flavour (Phosh, GNOME Mobile, Plasma Mobile): `nura/nura-to-vibeos`, see
[nura/README.md](nura/README.md).

**Our four devices**: `sudo image/build-device.sh s10e|poco|s5e|s20`, then `image/build-zips.sh s10e|poco|s5e|s20`.
Its inputs are device stages of our own phones (a kernel build and its modules, firmware read from the phone's own
vendor and modem partitions, U-Boot builds, the device's units and settings), named in `local.conf.example`. They are
not in this repository, so the script is a record of how those zips are put together rather than something to run
elsewhere. A device zip has the version of the system image it is built against (`SYSIMG`'s
`/etc/vibeos/system-image`; `DEVICE_VERSION` overrides it).

**The S20 FE** takes the whole phone: its system zip makes all of `userdata` the partition named `vibeos`, and the
device zip writes BOOT and the power-on logo in `up_param`. Only that device zip makes the phone start afterwards, so
it runs first as well: with no VibeOS system on the phone it checks the phone, changes nothing and leaves a note in
recovery's `/tmp`, and only with that note does the system zip offer the whole phone (it refuses otherwise). The
order is device zip, system zip, device zip again, in one recovery session. LineageOS Recovery stays in RECOVERY, the way back
(Volume Down at power-on: U-Boot's menu). BOOT is `s20/make-boot.sh`'s: the stock BOOT's header and DT table, the
shim with U-Boot (branch `r8s-ub13`) as its kernel, and a FIT of the release kernel, with `s20/build-initramfs.sh`'s
initramfs built in, as its ramdisk. `s20/check-boot.py` holds it to what a public image must start: U-Boot's normal
entry names `vibeos` without `r8s.debug`, the FIT's kernel is the one whose modules the package carries, its
`/init` is `s20/init`, and it carries the regulatory database and no SSH key. On the first boot `r8s-efs-import`
reads the phone's own modem NV data (once, only when EFS's checksum vouches for it) and Wi-Fi MAC (every boot, into
`/run`) from EFS, which it sets read-only and never mounts.

**The same for the apt archive**: `image/build-apt-device.sh s10e|s5e|poco DEVDIR OUTDIR` splits the folder's
`vibeos-device-DEVICE` (version 0.1.3+1 in the 0.1.3 zips, no epoch) into `vibeos-device-DEVICE` 1:0.1.4 (firmware,
units, settings, `vibeos-kernel-install`), `vibeos-kernel-KVER` (the kernel's modules: one package per `uname -r`, so
a later kernel's modules never replace the ones an older kernel still needs) and `vibeos-kernel-DEVICE`, which
depends on the current one. The modules change package without being deleted: the kernel package Replaces the old
device package and is unpacked first (the new device package Pre-Depends on it). Nothing in them writes where a
boot loader reads a kernel: that is the device zip's. The S10e's `/boot/s10e` files stay byte for
byte and belong to no package after the upgrade (its preinst diverts them while dpkg would delete them). The POCO's
loses the ESP hooks (an initrd built on the phone, copied to the ESP, kills the modem) and sets
`update_initramfs=no`. Never the S20: its kernel goes only through kexec-tested BOOT writes.

## Tests

`test/zip-test.sh SYSZIP DEVZIP PRE SYSKEYS -- DEVICE` runs the system zip and then a device zip in one chroot of
LineageOS recovery's ramdisk (mksh and toybox under qemu-user), each with its own update-binary and updater-script as
recovery runs them, on a loop device with 4096-byte sectors holding an S10e-shaped GPT (`S20=1` or DEVICE `s20`:
the S20 FE's, `OUT/work/test/sda-real-s20.img`, where `fresh`, `existing` and `wholed` are the cases; `PREDEV=1` runs
its device zip once before the system zip, `EXPECT=refused` checks the system zip refuses without that run). It checks every partition
the zips may write and that the others are untouched, the root's file system and its sums, the boot pieces byte for
byte, and that nothing identifying was printed. It needs `OUT/work/test/sda-real.img` (a sparse copy of an S10e's
`sda` with only its GPT; `test/gpt-model.py FIRST OUT` makes one from a phone's first sectors, with every GUID
replaced and nothing past the table copied) and `OUT/work/test/r` (`nura/test/recovery-chroot.py RECOVERY.img OUT/work/test/r` from a
LineageOS recovery image), qemu-user-static with binfmt, and `sudo -n`. Two second sessions on the same disk:
`AGAIN=KEYS` runs the system zip alone (after an S5e image install, the old extent list at the end of recovery must
be gone and the rest of recovery untouched; `TAIL_OUT` keeps that tail for `init-test.sh`), and `NEWDEV=ZIP` runs a
newer device zip alone over the system the first session installed, as on a phone already on VibeOS: a file in
`/home/user` and a NetworkManager connection planted in between must stay as they were, and the root's payload, its
debs and the boot pieces must be the new zip's. The system zip of 0.1.8 on (part 1 of 2) asks nothing: SYSKEYS is
empty, and on the S10e's table (getprop answers nothing: a device it does not know) it must take the whole of userdata
as `linux` (`fresh`, mode `whole`) or use an earlier `linux` again (`wholed`, mode `existing`). For `fresh` the
table needs its backup half, which `gpt-model.py`'s copy of a phone's first sectors does not have: the zip keeps the
whole table for the way back, and on a table without it stops with nothing changed ("cannot read this phone's
partition table"), so `fresh` runs on a copy of `sda-real.img` with the backup header and entries written where the
primary header says (its alternate LBA, the last sector) in another `VIBEOS_OUT`; with `S20=1` and
`EXPECT=refused` (r8s) it must refuse without the S20 FE's device zip first. `nura/test/zip-test.sh` with `SYSZIP=`
runs it with a converted device zip after it, on A/B and A-only disks (see nura/README.md). `ZT_KEEP=1` (both
harnesses) moves the fake disks and the zips' test copies into the run's own folder instead of removing them, and
refuses a `ZT_ID` whose folder is there already.

`test/zip-test.sh FULLZIP full PRE -- s10e|s20|s5e|nabu` runs a one-zip install (`build-zips.sh full`) the same way, with no
keys: no question may show, the partition must be the only one of its name and end at the disk's last usable block,
`boot` must be the zip's boot piece (U-Boot on the S10e) with the rest zeros, and `recovery` and every other
partition but userdata, up_param and the harness's metadata must be untouched. `HELD=1` keeps a dm map over userdata
the installer cannot remove, as a recovery with metadata encryption does: the first session must stop after the table
is written and say to restart and install again, and a second one must install. `FAGAIN=1` then runs the zip once
more over the VibeOS it installed: no question, the same table and boot, and a file in `/home/user` and a
NetworkManager connection planted in between must be gone. With DEVICE `s5e` the disk is the Galaxy Tab S5e's
(`OUT/work/test/sda-s5e.img`, made by `test/gpt-s5e.py OUT`: its 57 partitions as read from a tablet, on 512-byte
sectors, GUIDs of its own) and the PRE cases `fresh`, `wholed` and `r3stuck`: `boot` must be U-Boot and zeros,
`recovery` the zip's `recovery.img`, zeros up to its last 512 KiB and there the table from before (also in the root),
misc boot-recovery. `fresh` and `r3stuck` install `inplace`: the table byte for byte as the session found it, userdata
still userdata, the root in it labelled `gts4lv_root` and its fstab mounting `/` by that label; `wholed` (a `linux`
already) is `existing`. `r3stuck` is the tablet as r3 left it: the backup half with userdata renamed `linux`, the
primary LineageOS's, and r3's copy of the table from before at the end of `recovery`, which must stay the copy kept.
Then the way back runs the copy's two `dd` lines with recovery's `dd` and must give the table from before back byte
for byte. `S5E_REC_BEFORE=FILE` starts with FILE (the dual-boot `recovery.img`) and an extent list in
`recovery`, as on a tablet with the dual-boot install: its LineageOS region must not be written again.
With DEVICE `nabu` the disk is the Xiaomi Pad 5's sda (`OUT/work/test/sda-nabu32.img`, made by `test/gpt-nabu.py
SDA LUNS`: its 31 partitions and its table as read from a tablet, 32 entries on 4096-byte sectors with zeros between
the backup's entries and header), the other LUNs' boot and per-unit partitions on a second disk
(`OUT/work/test/luns-nabu.img`), and getprop answers slot `_a` (`ZT_SLOT=_b`: slot b, which the zip installs into the
same way); PRE `fresh` or `existing` (the dual boot's `linux` of 53 GiB behind userdata, as on that tablet). That
slot's `boot` must be the zip's `boot_b.img`, zeros up to its last 512 KiB and there the table from before, its
`dtbo` zeros, both as they were before the first run, whole, in the root's `/var/lib/vibeos/install/`
(`boot_X-before.img`, `dtbo_X-before.img`, `boot-dtbo-before.txt`); every other partition (the other slot,
`vendor_boot_a`, `vbmeta`, misc) untouched; the last line on the screen "The tablet now restarts into VibeOS.", no
fastboot step; then the way back from that `boot`, as on the Tab S5e. The recovery chroots have no `dmsetup`, so with
`HELD=1` nothing takes the map down: the first run must stop as "Step 1 of 2", without "ERROR" and with `again=1`,
and the second run's copy of `boot` must be made again, as it was before the first run. The one-run path, where
`prepare` takes TWRP's map down, is tested only on a tablet.
`test/init-test.sh` runs the S5e's `/init` with a partition `linux` too (`linux`: it must check and boot it and leave
no dual-boot marker; `nofs`: no ext4 there, it must stay and touch nothing).

Both harnesses share `test/zip-test-full.sh`. With a zip that streams its parts from the package (`unzip -p` into
`dd`, since 2026-12-07), `memcheck` reads the memory log the installer leaves in recovery's `/tmp`
(`vibeos-mem.log`): the write path line (O_DIRECT for a partition, or "cached" where recovery's own `dd` says "bad
iflag=direct"), every part read back right after it was
written, the finish's files read back from the root, the log stopped as often as it started, and no file of half a
part's size left in `/tmp`. After a one-zip's payload, `fullroot` checks the root as a whole: every path of
`zip-divert.list` holds the zip's copy and its second path the package's own (dpkg's md5), nothing of
`zip-remove.list` is there, the system's directories are 755 as in the image (an overlay tree checked out 775 once
made `/`, `/etc` and `/usr` 775), Vibe's login entry starts it only in the background, and the S10e has its restart
fix. The test copies write the installer's pmsg lines to `/t/pmsg0`: in the chroot, `/dev` is the host's.

`test/setup-test.sh` runs `vibeos-zip-divert` first when the payload has a `zip-divert.list`, as the boot does, and
checks afterwards that every listed path still holds the overlay's copy, that the package's copy is beside it as
`.vibeos-deb` under a local diversion (or, where the line names a second path, the system package's own copy there,
with dpkg's md5), and that `dpkg --verify` of the device package, and of each such system package, is clean.

`test/efs-import-test.sh ROOTIMG` runs the S20 FE package's `r8s-efs-import` (the phone's own modem NV data and Wi-Fi
MAC, read from its EFS partition) in setup-test's installed root, against made-up EFS images: no EFS, one whose md5
does not vouch for the NV data, a good one, and the next boot over a changed one. The NV copy only when the md5
vouches for it (0600, in a 0700 directory), the MAC only in `/run`, nothing printed, and the EFS image byte-identical
afterwards with its device set read-only.

`test/zip-test-poco.sh SYSZIP DEVZIP CASE` does the same for the POCO X3 NFC, as root, in the POCO's own LineageOS
recovery (`OUT/work/test/rpoco`, made the same way from LineageOS surya's `recovery.img`), on two LUNs with the
POCO's partition layout: `stock` (userdata becomes `linux`), `existing` (an earlier install's `linux` is reused),
`again` (stock, then both zips once more), `rc3` (the GPT change stopped by a failed BLKPG, then a restart),
`abort` (existing, but part 1 of the root cannot be written, then a restart) and `devonly` (stock, then a restart and
the device zip `NEWDEV` alone, the planted files kept, its loader entry in the ESP). It checks that no key is read, the
tables and the GPT inside `linux`, that only `linux`, `boot`, `dtbo` and `vbmeta` change, and the root and the boot
pieces byte for byte. One case at a time.

`test/zip-test-poco.sh ZIP full CASE` runs the POCO's one-zip alone, with `POCO_LOS` naming a folder with LineageOS
22.2-20261102's `dtbo.img` and `vbmeta.img` (the release's `poco/boot`): `stock`, `existing` (Android's userdata and
an earlier `linux` behind it both go), `again`, `rc3`, `abort` (its unzip of part 1 cut short) and `refused` (dtbo
of another build: the zip refuses before it changes anything). No question; dtbo, vbmeta and recovery untouched;
U-Boot in boot; the ESP's files byte for byte plus `vibeos/gpt-before.bin` and `.txt`; the partition table from
before kept in `linux`, in the root and in the ESP, each byte for byte; and at the end the two `dd` lines of
`gpt-before.txt`, run with recovery's own dd, must put the table back as it was (`sfdisk --verify`).

It also models the SELinux of a real LineageOS recovery, which the chroot does not have. There the recovery domain
is permissive but the kernel's is enforcing, so a loop device fails every read and write: its worker thread may not
use the backing file that recovery's `losetup` opened. The zips therefore make SELinux permissive while their loop
devices exist (`loops_on` and `loops_off` in `zip/vibeos-lib.sh`). In the harness, a file stands for
`/sys/fs/selinux/enforce`, and its `losetup` refuses to set up a loop device while that file says enforcing. After
each zip, SELinux must be enforcing again.

`test/setup-test.sh DEVICE` runs the first boot's `vibeos-device-setup` on a copy of the system image with the
device's payload in it, offline in a chroot, and checks that every package installs and nothing is removed or
downloaded. With `OLD=DIR` it is an upgrade: an earlier device folder is set up first, then the new payload and
debs go in as the device zip puts them, and the setup must install the new versions with `dpkg --audit` clean,
restart once, and leave none of the files only the old device package had. With `OLD=DIR APT=DIR` the upgrade is
the archive's instead: after the old folder's first boot, apt-get installs `build-apt-device.sh`'s packages
offline. They must install, the modules' package must be unpacked before the device package, the modules and
depmod's files must be the kernel package's, `modinfo` must find the device's key modules, and the S10e's
`/boot/s10e` must be byte for byte as before and nobody's (the POCO: no ESP hooks, `update_initramfs=no`).

`test/init-test.sh DEVDIR...` runs the initramfs `/init` a device folder ships (the S10e's from its payload, the Tab
S5e's from the slot image in `boot/recovery.img`) under qemu-user in user, mount and network namespaces, with stubs
for everything that touches hardware (`test/init-case.py` runs one case). A normal start and one after a start that
died (a leftover boot-attempt marker or pstore record) must reach Mobian, the rescue entry must stay. On the S5e's
image layout a list that holds and maps an ext4 file system that fits it must start; no list (`INIT_RECOVERY_TAIL`:
the tail `zip-test.sh` kept), a list past the end of userdata and a list that maps no file system must stay, say to
install the device zip, and never check, mount or grow anything. The S20 FE's initramfs is built into its kernel:
`s20/build-initramfs.sh OUT` makes it (`s20/init`, static busybox, dropbear, kexec, e2fsprogs; no SSH key unless
`DEV=1`; with `REGDB_FROM=SYSTEM.img` wireless-regdb's regulatory database, which the built-in cfg80211 reads), and `init-test.sh OUT` runs that tree: the normal entry must start the partition named `vibeos` with no
shell, `r8s.debug` (U-Boot's "Rescue shell (USB)") must bring up telnet and SSH, and every start that stays must say
how to get a shell rather than open one.

`test/compare-rootfs.sh NEW.img REF.img OUTDIR` mounts two system images read-only and writes what differs to
OUTDIR: the packages and their versions, the manually installed ones, `/etc` and `/opt/gnome-mobile` file by file
(mode, owner, link target, sha256), and the files no package owns. A one-line summary of each goes to stdout.

`test/qemu-boot.sh SYSTEM.img OUTDIR` boots a copy of a system image with Debian's arm64 kernel on qemu's virt
machine (TCG, virtio-gpu, Mesa's software renderer) for `BOOT_WAIT` seconds (default 1200), and counts in its
journal what a first boot must show: the first-boot units, GDM, the vibeos session's GNOME Shell from `/opt`, the
home screen drawing, and no crash. It needs `qemu-system-aarch64` and the network (for the kernel).

`test/device-audit.sh DEVDIR...` lists what a device folder (`payload.tar`, every package in `debs/`, `boot/`)
would publish of the machine that built it: a resolv.conf backup or snakeoil key, the build user's or host's name in
a text file, a `/home/<user>/` or `/media/<user>/` path, an SSH key file (`authorized_keys`, a host key, a private
key) or a private key in any file, and every kernel's banner. `test/kernel-names.py` finds the kernels first,
decompressed wherever they sit: in an Android boot image or a recovery partition (gzip, xz or zstd at any offset),
in an EFI zboot image on the ESP, in a FIT image, and an initramfs inside a kernel; in every stream it opens it
looks for the same paths, `user@host` and key files in any cpio archive (an initramfs, an embedded config). A
kernel's banner names the user and host it was built as unless `KBUILD_BUILD_USER` and `KBUILD_BUILD_HOST` were
set. The names come from the machine it runs on (`AUDIT_NAMES` adds more). Binary files and compressed modules that
hold a name as a word are listed to look at, since a short host name can be part of a module alias, and so are
empty key files. It exits 1 on a leak, or when it finds no kernel.

`build-base.sh`, `build-system.sh`, `build-mutter.sh`, `build-mobile.sh`, `compare-rootfs.sh` and `qemu-boot.sh`
mount in a mount namespace of their own. A service that starts in the meantime (polkit, started for PackageKit's
refresh, say) copies the host's mounts into its own namespace, and an image mounted there stays mounted, with its
loop device busy, until that service exits. `zip-test.sh` and `setup-test.sh` mount on the host: a run that fails
on a busy device ("cannot mount Android's data") may have met such a service, and passes when run again.

## Known issues

### POCO X3 NFC: after many sleeps in one boot, the sensors stay off until a reboot

**What happened.** On 2026-12-05 a POCO slept 1000 times in one boot (RTC wakes about 13 s apart, the screen off,
both ADSP FastRPC servers stopped by `surya-sleep-prep` before the first sleep). When the screen came on, the first
start of both servers failed: `hexagonrpcd` could not attach to `/dev/fastrpc-adsp` ("Could not attach to FastRPC
node: No space left on device", ENOSPC, exit status 4), and the kernel logged nothing. Every later start failed the
same way, every 3 s, until a reboot: no rotation, light or proximity. The same POCO after 124 sleeps in one boot
attached at once, and after 2.5 h with the servers running, stopped and started without a sleep, too. A normal
night is far below 124 sleeps. It is not new: `surya-sleepd`, its settings and hooks, both units and
`hexagonrpcd` are byte for byte the same in the 0.1.6 stage and `vibeos-device-poco` 0.1.7 and 0.1.7+1, and so is
`fastrpc.ko` in 0.1.7 and 0.1.7+1.

**Why the servers stop for a sleep at all**, and keep doing so: frozen through a sleep, either of them makes the
ADSP crash at resume ("fatal error received: EX:kernel"), and after its restart the VA macro and a SoundWire
controller stay in a runtime-PM error: no sound card until a reboot. Measured on 2026-11-09, and again on
2026-12-05 with one 30 s sleep and both servers running. Restarting the ADSP is therefore no way out of the ENOSPC
either: a reboot is.

**What the device package does about it** (from 0.1.8): `poco/hexagonrpcd-start-limit.conf`, a drop-in for both
units, starts a failed server again after 10 s and gives up after five starts in five minutes, instead of a start
every 3 s for good. `poco/surya-sleep-resume` clears that count before its own start (the limit counts every start,
so a sixth screen-on in five minutes would otherwise find the servers refused), looks 3 s later for the servers'
attach error and logs one line of its own, `journalctl -t surya-sleep-resume`:

    sensors unavailable until reboot: fastrpc attach failed (ENOSPC)

(another error: `sensors unavailable: fastrpc attach failed (<the error>)`). `test/hexagonrpcd-limit-test.sh` checks
both.

**What is not known: what fills the channel.** ENOSPC from the attach fits the driver's context table for the ADSP
channel being full (`idr_alloc_cyclic` on the channel's `ctx_idr`, `FASTRPC_CTX_MAX` = 256 entries). It is not the
servers' retries: the very first attach after the 1000 sleeps failed. If the table is what fills, something takes a
context per sleep or per wake with no server running and never gives it back; step 1 shows whether it is the table
at all. Not scheduled; when it is:

1. A kernel with a few log lines in `drivers/misc/fastrpc.c` (no debugfs): at each suspend and resume (a PM
   notifier), the number of contexts allocated on the ADSP channel; on an allocation that fails, that number and,
   for every allocated context, its owner (tgid, comm) and its remote handle and method (`sc`).
2. One night on a POCO with that kernel: the 2026-12-05 run again (1000 RTC-timed sleeps, the screen off, the
   servers stopped), then the screen on. The counts show whether the table grows per sleep, per wake or only at
   the first start; the owners on the failed allocation show who.
3. The fix goes where it grows, then the same night once more: the count flat, and the start after 1000 sleeps
   attaches.

## Before a release's images

The images are built from packages that have booted on a phone, and only then. A phone, not only the tablet: some
of the shell runs only on a phone. In 0.1.3 the lock screen read a name whose import had been lost, so the extension
failed to enable on every phone and the session fell back to GDM's login screen, while the tablet, which never runs
that line, was fine.

1. The packages' own tests pass (`dpkg-buildpackage` runs them), among them the extension's `undefined-names`,
   which reports any name a module uses without declaring or importing it. It needs TypeScript's checker
   (`node-typescript` in the build chroot) and is skipped without it: the build log must show
   `undefined-names ... OK`.
2. The packages go onto a phone (`dpkg -i`), and the phone restarts. Then, on the phone, as the user, in the
   session (`XDG_RUNTIME_DIR=/run/user/$(id -u)`):

   ```sh
   gnome-extensions info shell@vibeos                     # State: ACTIVE
   journalctl --user -b | grep 'Extension shell@vibeos:'  # nothing
   loginctl show-seat seat0 -p ActiveSession              # the user's session, not the greeter's:
   loginctl show-session "$(loginctl show-seat seat0 -p ActiveSession --value)" -p Class -p Name   # Class=user
   ```

3. Only then `build-system.sh`, the device folders, the zips and their tests.
