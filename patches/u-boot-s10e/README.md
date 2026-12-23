# U-Boot for the Galaxy S10e, S10 and S10+ (beyond0lte, beyond1lte, beyond2lte)

The U-Boot the S10e starts Linux from (it sits in the recovery partition, and in the boot partition for a
whole-phone install), and the Galaxy S10's and S10+'s in their test one-zip. Eleven patches to
[chiffathefox/u-boot](https://github.com/chiffathefox/u-boot), branch `exynos9820`, at commit `dec4927b4ad5`
("exynos9820: add a readme"), which is the Exynos 9820 / 7870 U-Boot port for Samsung phones. One U-Boot carries the
three phones' devicetrees and picks one by the model S-Boot gives it; Linux runs that devicetree.

| Patch | What it does |
| --- | --- |
| `0001-exynos-mobile-Samsung-Galaxy-S10e-beyond0lte-Exynos-.patch` | exynos-mobile: a board entry for the S10e (model G970) |
| `0002-dt-bindings-clock-exynos9820-the-peric1-clock-ids.patch` | dt-bindings: the `CLK_*_PERIC1_*` clock ids the devicetree uses |
| `0003-dts-exynos9820-describe-more-of-the-SoC.patch` | dts: exynos9820.dtsi: watchdog, USI/I2C/SPI/UART, DisplayPort, PCIe, GPU, audio, camera, MFC and DECON blocks |
| `0004-dts-exynos9820-common-Bixby-key-opens-Recents-frameb.patch` | dts: the Bixby key reports KEY_APPSELECT; labels on the framebuffer and modem regions and an `iommu-addresses` entry on the framebuffer; a passive GPU trip in the TMU |
| `0005-dts-exynos9820-beyond0lte-add-the-Galaxy-S10e-device.patch` | dts: `exynos9820-beyond0lte.dts`, the S10e's devicetree (U-Boot's own, and the kernel's) |
| `0006-video-a-32x64-console-font.patch` | video: `CONFIG_VIDEO_FONT_32X64`, Terminus 16x32 with every pixel doubled |
| `0007-exynos9820-quiet-boot-of-Linux-from-the-linux-partit.patch` | the environment (quiet boot, Linux from the `linux` partition with booti, the Volume Down menu) and `exynos9820_defconfig` (beyond0lte in `CONFIG_OF_LIST`, no logo, no framebuffer clear) |
| `0008-dts-exynos9820-beyond1lte-beyond2lte-the-Galaxy-S10-.patch` | dts: `exynos9820-beyond1lte.dts` and `exynos9820-beyond2lte.dts`, the Galaxy S10 and S10+ devicetrees (the S10e's, with the 1440x3040 framebuffer, their batteries, the S6E3HA9 panel and the cameras off), in place of the two 39-line stubs the base has; S10 test build of 2026-12-11 booted on an S10 (SM-G973F) on 2026-12-19; S10+ not booted yet |
| `0009-dts-exynos9820-the-microSD-slot-of-the-S10e-S10-and-.patch` | dts: the microSD slot (`mmc@13d00000`, stock's sd2 pins, card detect gpa1-5, LDO2M and LDO15M; 4-bit SD high speed), the same on the three phones; and `# CONFIG_MMC_DW_EXYNOS is not set`, so U-Boot itself never drives the slot (its boot menu's fastboot would flash the card) |
| `0010-dts-exynos9820-tmu-throttling-starts-at-62-70-C-inst.patch` | dts: the TMU's passive trips 62-70 C instead of 80-85 C (the big cores' 520 MHz cap at 80 C, the GPU's at 65 C); suggested by catbomb (XDA forums) |
| `0011-exynos-mobile-the-boot-menu-s-entries-say-VibeOS.patch` | the Volume Down menu's first two entries say "VibeOS" and "VibeOS, previous kernel" (they said "Mobian"); the labels only, the same length, what each entry runs unchanged |

`series` lists them in order.

The S10e's `uboot.img` of 0.1.9 to 0.2.4 (sha256 `6fc361a5...`) was built from the tree of 0001-0007, 0009 and 0010
(the microSD and GPU thermal-trip changes of 2026-12-08 and 12-10; see "How this set was checked"). The image with the
VibeOS labels is that same tree with 0011 applied, built as below with its own pins (`.scmversion`, the version's
`Dec 10 2026 - 15:16:57 +0100` and the FIT time stamp `1796912242`): its `u-boot.bin` (sha256 `ec35754c5bbbf2a1...`)
differs from the shipped one in ten bytes, all in the two labels ("Mobian" and "VibeOS" share their third letter),
and packed over the shipped `uboot.img` it makes `uboot.img` sha256 `c3761acd80f97d9d...` (`S10E_UBOOT` for
build-device.sh). It reaches a phone only with a new device zip (a whole-phone install); no package writes U-Boot.

## What ships

- **0.1.4.3 to 0.1.8** (the S10e): patches 0001-0007. `u-boot.bin`, sha256 `d74392cdce194e2e...` (1038600 bytes;
  "U-Boot 2026.01-gdec4927b4ad5-dirty (Nov 09 2026 - 03:28:47 +0100)"), the kernel of an Android boot image:
  `uboot.img` in the device zip (4 MiB, `0077c4ce...`) is that image, and the device packages of 0.1.4.3, 0.1.5 and
  0.1.6 write those 4 MiB to the recovery partition (and to boot for a whole-phone install).
- **The S10e since 2026-12-10, and the one-zips of 0.2.4 and 0.2.4+1**: patches 0001-0007, 0009 and 0010 (0008 only
  changes the S10's and S10+'s devicetrees). `u-boot.bin` `d0de31b84a172764...` (1035472 bytes; "(Dec 10 2026 -
  15:16:57 +0100)"), zero-padded to 0.1.8's kernel size in 0.1.8's `uboot.img` with nothing else changed:
  `uboot.img` sha256 `6fc361a59f718c853d43ad2ef088824294a67e5e6636015050a7521422d0d4a9` (the padded U-Boot in it
  `f7465ab4...`). On the owner's S10e (BOOT) since 2026-12-10.
- **The S10 and S10+ (test one-zip)**: all ten patches. `u-boot.bin` `a7ac325f388679ad...` (1088312 bytes, the same
  pins), in each phone's own boot image header (`image/s10e/make-uboot-img.py` with LineageOS's recovery image for that
  phone): `uboot-beyond1lte.img` `e223e6ecd01f0a3f...` (recovery of lineage beyond1lte 20261211, `b99b3bf7...`),
  `uboot-beyond2lte.img` `ac83504f212cdc32...` (beyond2lte 20261205, `0480749e...`). Its code (`u-boot-nodtb.bin`)
  and its S10e devicetree are the S10e's U-Boot's byte for byte; only the S10's and S10+'s devicetrees in the FIT
  differ, so it is a different file (and too big for the S10e's padded slot). The S10 test zip of 2026-12-11 had
  0001-0008 on 0.1.8's code (`b8196d43...`, `63d83c90...`): no microSD slot, the old trips, U-Boot's MMC driver on.

## Build

    git clone https://github.com/chiffathefox/u-boot -b exynos9820 && cd u-boot
    git checkout dec4927b4ad5 && git am PATCHES/u-boot-s10e/*.patch     # the S10e's: all but 0008
    make CC=aarch64-linux-gnu-gcc CROSS_COMPILE=aarch64-linux-gnu- exynos9820_defconfig
    make CC=aarch64-linux-gnu-gcc CROSS_COMPILE=aarch64-linux-gnu- -j"$(nproc)"     # u-boot.bin

or, with the release's pins (below), `image/s10e/build-uboot.sh TREE OUT` on the patched tree. The boot images:

    s10e/make-uboot-img.py --into UBOOT-0.1.8.IMG OUT/u-boot.bin uboot.img                    # the S10e
    s10e/make-uboot-img.py RECOVERY-beyond1lte.img OUT/u-boot.bin uboot-beyond1lte.img s10e/uboot-ramdisk.cpio.gz

(the dependencies are those of the base's own README). The boot image is an Android boot image whose kernel is
`u-boot.bin`; the shipped one reuses the header, the recovery devicetree overlay and the ramdisk slot of
LineageOS's recovery image for the phone (not part of this change, and not in this folder). With `mkbootimg`:
`mkbootimg --kernel u-boot.bin -o boot.img`, as the base's README does.

To get the shipped bytes the build pins three things, as the release build does: `.scmversion` holding
`-gdec4927b4ad5-dirty` (the checkout is a commit here, "dirty" there), a `date` in `PATH` that answers
`date -d @1794191327` for the `+FORMAT` call (with `TZ=Europe/Berlin`: Nov 09 2026 - 03:28:47 +0100), and the time
stamp of the FIT that holds the devicetrees (`fit-dtb.blob`), which `mkimage` takes from `SOURCE_DATE_EPOCH`
(`1794191329`) when it is set. Without them the file differs in the version string and in those four bytes only.
The 2026-12-10 build's pins are `1796912217` (Dec 10 2026 - 15:16:57 +0100) and `1796912242`, `build-uboot.sh`'s
defaults.

## How this set was checked

2026-12-19 (patches 0009 and 0010): `git am` of 0001-0007, 0009 and 0010 on `dec4927b4ad5` gives the tree the
S10e's 2026-12-10 U-Boot was built from, file for file but for blank lines in two of the new nodes (the devicetrees
come out the same); `build-uboot.sh` on it gives that build's `u-boot.bin` (`d0de31b8...`), `u-boot-nodtb.bin` and
`fit-dtb.blob` byte for byte, and `make-uboot-img.py --into` 0.1.8's `uboot.img` gives `6fc361a5...` byte for byte.
With all ten patches the S10e's DTB is the same bytes; the S10's and S10+'s differ from the 2026-12-11 test build's
only by the microSD nodes and the eight trip temperatures (decompiled and compared). The slot's wiring is the S10e's
on the S10 and S10+ in LineageOS's kernel devicetrees (`dwmmc_2`, `dwmmc2_cd_ext_irq` on gpa1-5, LDO2M `vqmmc` and
LDO15M `vmmc`: the same in `exynos9820-beyond{0,1,2}lte_common.dtsi`, no revision overrides them).

Before (0001-0007):

- The shipped build's tree was the base plus nine edited files and two new ones (`exynos9820-beyond0lte.dts`,
  `include/video_font_ter32x64.h`), all eleven are in the patches. After `git am` the tree equals that tree file for
  file (11 of 11 equal).
- `exynos9820_defconfig` gives exactly the `.config` of that build.
- Rebuilt from a fresh clone of the base with the patches, nice 19: `u-boot-nodtb.bin` is **byte for byte** the build's;
  `u-boot.bin` is byte for byte the shipped one (sha256
  `d74392cdce194e2ee3ac5426134da47694e4f8d1c9542516a6de853829b5f56c`) once the FIT time stamp is pinned as above, and
  it is exactly the kernel of the shipped boot image.
- The public `u-boot-s10e.patch` of linux-beyond0lte (`mobian/uboot/`) does not carry these exact files (its
  dt-bindings header and three devicetree files differ); this set is the tree the shipped binary was built from.

## Licence

U-Boot is GPL-2.0-or-later as a whole; each patch is under the licence of the files it changes, as their SPDX lines
say: `exynos-mobile.c` GPL-2.0, the devicetree files GPL-2.0 OR BSD-3-Clause (`exynos9820-tmu.dtsi` GPL-2.0), the
clock dt-bindings header GPL-2.0-only OR BSD-2-Clause, and the rest GPL-2.0-or-later. The 32x64 font is U-Boot's `video_font_ter16x32.h` (a Terminus font
copied from Linux, GPL-2.0) with every pixel doubled. The devicetree sources keep their
`GPL-2.0 OR BSD-3-Clause` headers. Credits: the U-Boot project; chiffathefox, whose Exynos 9820 port this is
built on; the authors of the Linux Exynos 9820 devicetree work the files descend from. The patches are by pulpoff.
