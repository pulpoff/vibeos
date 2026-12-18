# OnePlus 6T on a mainline 7.4 kernel

The 6T's zip takes JumpLink's kernel 7.4 (see [README.md](README.md#oneplus-6t-jumplinks-kernel-74)): release 1 now,
release 2 with #43. This page is the state of a VibeOS root on that kernel as of 2026-11-29, what was found on the way
and what is still open.

The same kernel (linux-fajita `fajita-7.4.0-rc2-3`) is also in
[Atoll 0.2 Preview 1](https://github.com/atoll-os/atoll/releases/tag/image%2Ffajita%2F0.2.0-preview1), an installable
image for the 6T built on this zip's steps; its release notes list what was measured on a 6T.

## Kernel

- Base: [sdm845-mainline](https://gitlab.com/sdm845-mainline/linux) `v7.4-wip`, Nura's config plus
  `INPUT_QCOM_PMI8998_HAPTICS=m` (vibration) and `VIDEO_LC89821X=m` (the focus actuators).
- Extra commits on top, in release 1: the focus actuators wired up with their `vio` supply, the 10nm DSI PLL digtop
  fix, and since 2026-11-26 the fixes for calls: the tfa98xx speaker amplifier accepts a call's front end (speaker
  in calls) and the WCD934x RX0–RX2 digital gains stop at 0 dB (the earpiece clipped at PipeWire's 100 %, which was
  +40 dB). The panel's backlight callback now restores DSI low-power mode when a brightness write fails, as every
  write with the display off does. Tree: [JumpLink/linux-fajita](https://github.com/JumpLink/linux-fajita) branch
  `op6t-fixes-1126`, 17 commits on a history-less import of `v7.4-wip` (the last reverts an earlier MM1 interconnect
  workaround, see Screen blanking), then `v7.4-wip`'s move to `fb1b9ff838cf` as one more commit (an LG panel rename
  and an sdm845-hdk fix, nothing for the 6T).
- Pre-release [fajita-7.4.0-rc2-1](https://github.com/JumpLink/linux-fajita/releases/tag/fajita-7.4.0-rc2-1)
  (tag at `6c315d6074fe`): boot image, `Image.gz-dtb`, modules, config, and the ModemManager and NetworkManager
  builds deep sleep needs, as arm64 debs with their patches.
- Pre-release [fajita-7.4.0-rc2-2](https://github.com/JumpLink/linux-fajita/releases/tag/fajita-7.4.0-rc2-2), built
  by the repository's CI from branch `op6t-camera` (`817fd85e5ede`): `v7.4-wip` at `fb1b9ff838cf`, the CAMSS
  interconnect votes (from linux-media), Lolren's IMX371, IMX376 and IMX519 fixes, mojavemesa-lgtm's charger patches
  and an ath10k fix for the WLAN disconnect. With it go ModemManager `+fajita7`, NetworkManager `+fajita1` and
  libcamera `+fajita10` with the 6T's tuning files; the libcamera the 6T should carry is `+fajita14` (#46's `+fajita12`, the shader's low bits and the digital gain limit from the tuning). The
  release's notes list every patch.
- Command line: VibeOS 0.1.3's plus `fw_devlink.sync_state=timeout`.
- Test variants ran with `fastboot boot` against the installed VibeOS 0.1.3 root. They differ only in the
  command line (`module_blacklist=…`), repacked with mkbootimg: header v0, base 0, kernel offset 0x8000,
  ramdisk offset 0x1000000, tags offset 0x100, page size 4096.
- Since 2026-11-24 a kernel of this tree lives in `boot_a` for daily use, written with `dd` from the running system
  and read back; release 2 was checked with `fastboot boot` of the CI's own image. Never switch slots with `qbootctl
  -s` on the 6T: it gave `boot_b` the GUID of `abl_b`, and the bootloader then refused both slots until the GPT
  attributes were repaired over EDL.

## How to watch a test kernel

A crash ends in Qualcomm's CrashDump mode, which leaves pstore empty and the journal without that boot.
(Without the drop-in under "Journal" below, the journal keeps no earlier boot at all, crashed or not.)
Only a log streamed to the PC while it runs survives. On SDM845 the WLAN firmware runs on the modem DSP,
so the stream goes over the USB network (`vibeos-usb-net`, PR #7):
`ssh user@172.16.42.1 'sudo dmesg -w'` on the PC, written to a file.

## Status

| Area | 7.4.0-rc2 (release 1, and release 2 where it says so) |
|---|---|
| Boot to the desktop, WLAN, USB network | works |
| Screen blanking (GNOME idle, DPMS) | fixed with `fw_devlink.sync_state=timeout` on the command line: 7.4 reset once the display went off, because the GPU's GMU node has no driver of its own and gcc/gpucc never reached `sync_state()`. With the option, 13 min display off and 5 DPMS cycles plus GNOME's blank survive; without it the first DPMS off resets. An earlier workaround kept BCM MM1 voted in the RPMh sleep set; it also kept the SoC out of deep sleep and was reverted |
| Normal reboot from `boot_a` | works, SSH after ~32 s |
| Bluetooth | works once the controller has an address: the 6T DT and bootloader give none, so the QCA chip stays "unconfigured" and BlueZ hides it. A boot service sets one derived from `androidboot.serialno` (`btmgmt public-addr`, retried until the firmware download finished; #9). The WLAN address comes from the serial the same way (#23) |
| Battery (bq27411), WLAN, sound cards | detected; battery reads 100 %, 4.385 V, full charge 2.43 Ah of 3.64 Ah design (aged cell). `energy-full-design` missing in DT (warning) |
| Modem | works with a SIM: LTE, registered, `connected`. The modem reads the card but opens no provisioning session by itself (ModemManager: `sim-missing`); `qcom-uim-provision` opens it before ModemManager starts (#12). The 6T-own firmware from `modem_a` behaves the same as the enchilada files. Do not stop/start the modem remoteproc: it sent the phone into Qualcomm CrashDump once |
| Calls | work, judged by ear on landline calls. CS (CSFB): both directions with #24 and #25. VoLTE: registers at boot for a 1&1 SIM with `qcom-volte-provision` (#29, open) and 81voltd waiting for ModemManager's modem (#28); speech both ways, the radio stays on LTE. Speaker in calls: #26, #27 and the tfa98xx kernel fix. Earpiece volume: normal with the 0 dB gain limit |
| Camera focus (lc89821x) | works: the actuators share the CCI bus whose pull-ups hang on `cam_vio_1p8`, which their node did not request (`-110` while the sensor slept). With `vio-supply` (linux-fajita `175fde03c`, `c7f666693`) focus moves on both cameras with runtime PM on |
| DSI PLL warning at probe | fixed: the clock core enabled the 10nm PLL before the PHY's digital top was powered, so the lock failed and the count went unbalanced. linux-fajita `e9ac0107b` powers digtop with the PLL bias, as on 7nm; no WARN at boot, display and touch fine |
| ramoops | the region at `0xac300000` survives CrashDump intact (read with a Sahara memory dump), but not a reboot: after a cold or warm reboot the zone headers come back with bit errors or uncorrectable, so pstore is empty. Practical path: after a panic, dump the region from CrashDump ([linux-fajita#4](https://github.com/JumpLink/linux-fajita/issues/4)) |
| Audio | playback path works (tfa98xx up, no xrun); microphone works after a fresh boot (UCM HiFi Mic1 `hw:0,1`, Mic2 `hw:0,3`, PipeWire default source has signal); the zeros seen earlier came after long uptime and did not reproduce, the dmesg "no backend DAIs" lines also appear in good runs. Vibration: works (`qcom_pmi8998_haptics`, an FF_RUMBLE effect is felt). Plymouth: to test |
| Charging | release 2 carries mojavemesa-lgtm's charger patches; charging is not retested on this phone yet |
| WLAN disconnect | release 2: with the ath10k fix (David Heidelberg, RFC) a disconnect took 555 ms in our test |
| Suspend | s2idle reaches the SoC's deep sleep with a SIM and VoLTE, given two userspace fixes: NetworkManager disconnects only its own bearer on sleep (#30, merged; before, it dropped the IMS bearer, 81voltd reconnected it and that woke the phone), and ModemManager turns the bearers' WDS event reports and the profile manager's "profile changed" events off while the phone sleeps (#31, merged, with upstream MR !1511; each woke 4 of 4 suspends 1 ms after entry, with both off 4 of 4 suspends of 120 s ran the full time). ModemManager `+fajita7` (#32) also reports the data link's MTU instead of the modem's 1500, which NetworkManager failed to set every 30 s. The modem's IPCRTR channel stays a wakeup source, so calls wake the phone. Daily use: 21 min in deep sleep, an incoming call woke it and worked, about 3 % battery in 1 h 40 min. Open: a call answered from deep sleep takes a few seconds until both sides hear each other; wake by SMS untested. With the cable in during suspend, USB stays dead afterwards (dwc3 run/stop off) until the USB role is switched to `host` and back |
| Camera image | release 2: all three cameras stream (rear IMX519 and IMX376, front IMX371), also with the display off, through the CAMSS interconnect votes and Lolren's sensor fixes. Release 1's IMX519 delivered only zeros, even its own test pattern. On the image's `+surya20` libcamera the IMX376 and IMX371 stay black: without a `CameraSensorHelper` for them its soft-ISP AGC computes `again nan`. #46 has the sensor helpers and the rest of the soft ISP work; the exposure targets of the IMX376 and the front camera are not checked in daylight yet. The first two or three frames after a camera switch still have a yellow cast |
| Video recording | works at 1080p with x264enc; Venus fails to init its HFI on the first encoder probe and recovers, so the probe picks x264enc (PR #10) |
| Journal of earlier boots | lost at every boot, crashed or not, until a drop-in turns the age limit off. The PMIC's RTC (`rtc-pm8xxx`) cannot be set and reads 1970-01-12 at each boot, so the boot's first journal entries are stamped 1970. Once NTP sets the clock, journald's `MaxRetentionSec=1week` (`mobian-tweaks-common`'s `journal-max-retention.conf`) deletes every journal file whose first entry is older than a week, judged by the time in its name: on 2026-12-06 the one archived file left was `user-1000@…-000000ed909bfe52.journal` (first entry 1970-01-12 19:25 UTC), deleted and still held open by journald, and `journalctl --list-boots` listed only the running boot. `/etc/systemd/journald.conf.d/zz-keep-earlier-boots.conf` with `[Journal]` `MaxRetentionSec=0` overrides it (`systemd-analyze cat-config` ends with it); journald's size limits stay. With it the earlier boots are kept: on 2026-12-09 `journalctl --list-boots` listed the running boot and the two before it, back to 2026-12-06, both of which ended in an orderly reboot |
| Boot reliability | about 1 boot in 9 hangs 6 to 13 s in: a silent freeze after the DSPs come up, a modem SFR watchdog (`SSR`, then CrashDump), or `msm_dpu … vblank wait timed out` followed by a freeze. No Oops in any of them. Countermeasure in the root: systemd's `RuntimeWatchdogSec=20s` keeps qcom_wdt armed, `panic_on_oops=1` with `kernel.panic=5`, `download_mode=0`; a watchdog bite still lands in CrashDump, which a PC watcher leaves with a Sahara `reset` after reading ramoops, and the phone boots again on its own. Two of the hangs began with the modem crashing 1.3 s after it came up, then the system did not survive the modem's restart. A later count gave about 3 hangs in 10 boots of release 1, each recovering on its own; release 2 is not counted yet |
