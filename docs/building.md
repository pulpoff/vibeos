# How VibeOS is built, packaged and installed by hand

For people who build VibeOS, package it or put it on a device themselves. To install it on a supported phone, the
[README](../README.md#install-in-three-steps) is quicker. App developers: [docs/developer](developer/README.md).

- [How it is built](#how-it-is-built)
- [Packages](#packages)
- [Requirements](#requirements)
- [Install with apt](#install-with-apt)
- [Single-zip install images](#single-zip-install-images)
- [Build from source](#build-from-source)
- [Installer images](#installer-images)
- [Not in these packages](#not-in-these-packages)

## How it is built

VibeOS is not a shell of its own and does not use Phosh. It is:

- **a GNOME Shell extension** (`shell@vibeos`) that replaces the shell's top panel, overview and lock screen with a
  touch device's: gesture navigation (swipe up for home and recents, in from an edge for back), the status bar, the
  shade and quick settings, heads-up notifications, the lock screen and PIN pad, the always-on display, rotation;
- **a session** (`vibeos`) for GDM, or a systemd unit for a device without a display manager;
- **the VibeOS launcher**, the home screen: a Wayland client drawn with Vulkan, or OpenGL ES where the GPU has no
  Vulkan driver, with pages, a dock, an app drawer that follows the finger, widgets, icon packs and icon shapes, and
  tilt-parallax wallpapers;
- **the apps** ([the README](../README.md#the-apps) lists them), in GTK 4 with their own Material 3 widgets
  (`libvibeos`, `libspongy`);
- **system helpers**: the lock screen's PIN check (PAM), waking from suspend for alarms and reminders, a GPU clock
  boost while the screen is touched, and a mobile data profile for every new SIM.

**Which GNOME Shell.** Phones run GNOME Shell's mobile branch: gnome-shell-mobile and mutter-mobile, branch mobile-51
(GNOME Shell 51.1.mobile.22), built into `/opt/gnome-mobile`. Debian's own gnome-shell 51.0 loads the extension, but
on a phone it crashes (SIGSEGV) right after the lock screen is unlocked. These packages do not include the mobile
shell; the device images do.

## Packages

| Package | What it is |
|---|---|
| `vibeos` | Metapackage: the extension, the session, the launcher and the apps |
| `gnome-shell-extension-vibeos` | The GNOME Shell extension |
| `vibeos-session` | The "VibeOS" session (GDM, or a systemd unit with no display manager) |
| `vibeos-daemons` | The PIN check, alarm wake-ups, the touch GPU boost, and the system colours (`vibeos-theme`) |
| `vibeos-launcher` | The home screen |
| `vibeos-dialer`, `vibeos-messaging`, `vibeos-contacts`, `vibeos-browser`, `vibeos-camera`, `vibeos-gallery`, `vibeos-files`, `vibeos-clock`, `vibeos-calendar`, `vibeos-calculator`, `vibeos-weather`, `vibeos-compass`, `vibeos-dictate`, `vibeos-vibe`, `vibeos-software`, `vibeos-installer`, `vibeos-settings`, `vibeos-terminal`, `vibeos-video`, `vibeos-documents`, `vibeos-notes`, `vibeos-info` | The apps (the Gallery, Documents, Notes and Info come with `vibeos` itself; the others are its recommendations) |
| `vibeos-obd2` | OBD2, a car's sensors and trouble codes through an ELM327 adapter: installed from Software, not with `vibeos` |
| `vibeos-getit` | Getit, a torrent client (libtorrent) with downloads in the background: not in the metapackage, installed from Software |
| `vibeos-speech-common` | The speech settings Dictate and Vibe share (the vibeos.Dictate schema) |
| `vibeos-sounds` | LineageOS's ringtones, notification sounds and alarm sounds, with its defaults (Orion, Argon, Hassium): what Settings picks from and the Phone, Messages, the Clock and the shell play (`sounds/README`) |
| `vibeos-podcasts` | Podcasts, the podcast player; not in the metapackage: installed from Software |
| `vibeos-racer` | Racer, an arcade rally across a paper map (OpenGL ES 3.0, libmanette for game pads); not in the metapackage: installed from Software |
| `vibeos-navi` | Navi, car navigation with MapLibre Native inside; built on its own by `apps/navi/pkg/build-deb.sh`. Installed from Software, not by `vibeos` (from 0.3.0: a phone that had it keeps it, and System update keeps it up to date) |
| `vibeos-car` | Car: the phone on a car's screen, wireless or by USB; installed from Software, not by `vibeos`. Its H.264 encoder where the phone has none is OpenH264 (Cisco, BSD-2-Clause), Debian's own package, through GStreamer |
| `vibeos-sandbox` | The sandbox the apps installed from Software run in, with Android's permissions: they ask for the camera, the microphone and the location |
| `vibeos-iconpack-vibeos` | The VibeOS icons, the default: large Material Symbols glyphs on squircles in each app's colour |
| `vibeos-iconpack-gnome-free` | gnome-free (called Round before): white glyphs on gradient discs |
| `vibeos-parallax-solar-system` | The default wallpaper: a tilt-parallax solar system from NASA's public-domain images |
| `sim-apn` | Sets up a mobile data profile for every new SIM |
| `vibeos-unifiedpush` | Push messages for the apps: one connection to the push server for all of them (UnifiedPush) |
| `libvibeos-1-0`, `libspongy-1-0`, `libspongy-gtk-1-0`, `gir1.2-spongy-1`, `fonts-vibeos-roboto` | The apps' Material 3 widgets, Android-style scroll physics, and Roboto |
| `fonts-vibeos-sansflex` | Google Sans Flex, unmodified from Google's release: the shell's own font where it is installed, and a choice in Settings' Font (`vibeos` recommends it) |

Dictate's and Vibe's speech recognisers are [Moonshine](https://github.com/moonshine-ai/moonshine) (MIT; English, German,
Spanish, with punctuation) and [Vosk](https://alphacephei.com/vosk/) (Apache-2.0; French, Italian, Russian). They are
not built from this tree: `tools/vibeos-dictate-speech/build-debs.sh` packages their own releases as
`vibeos-dictate-moonshine`, `vibeos-dictate-vosk` and one package per language (`vibeos-dictate-en`,
`vibeos-dictate-de`, …). The release carries them. Hebrew and Ukrainian are heard with models fine-tuned for each
(`vibe-stt-fast-hebrew`, `vibe-stt-fast-ukrainian`), and English also with NVIDIA's Parakeet
(`vibe-stt-parakeet-english`), all three installed from Software.

The release also carries **mutter 51.0-3+gp1**: Debian's mutter 51.0-3 with the five patches in
[`patches/mutter`](../patches/mutter). A phone needs two of them: one keeps the panel powered for the always-on
display, the other lets a 1080x2280 panel use scale 3. Without them VibeOS still runs, but with no always-on
display and at scale 2.5. All five patches do nothing on a desktop.

[`patches/`](../patches/README.md) holds the source changes of every open-source package VibeOS ships in a changed
build (mutter, the mobile shell, ModemManager, libcamera, WebKitGTK, iio-sensor-proxy, hexagonrpc), with the
version each applies to, how to rebuild it, and where it ships.

## Requirements

- Debian unstable (sid) or Mobian staging, arm64, with GNOME Session 51 and GNOME Shell 51. On a phone that means
  the mobile branch in `/opt/gnome-mobile` (see above), started by a drop-in for the session's shell unit,
  `/etc/systemd/user/org.gnome.Shell@vibeos.service.d/50-mobile.conf`:

  ```ini
  [Service]
  ExecStart=
  ExecStart=/opt/gnome-mobile/bin/gnome-shell --mode=%i
  Environment=GSETTINGS_SCHEMA_DIR=/opt/gnome-mobile/share/glib-2.0/schemas
  ```
- A device with a working mainline kernel: display and touch, and ModemManager for calls and SMS on a phone
- Vulkan or OpenGL ES 3.0 for the launcher (Mesa: panvk or Panfrost on Mali, Turnip or freedreno on Adreno; on the
  CPU alone, with lavapipe, it works, slowly)

## Install with apt

On a phone or tablet that already runs Debian or Mobian, the simplest way is the signed apt archive at vibeos.top,
which also brings every later release:

```sh
sudo curl -fsSLo /usr/share/keyrings/vibeos-archive-keyring.gpg \
  https://vibeos.top/apt/vibeos-archive-keyring.gpg
sudo curl -fsSLo /etc/apt/sources.list.d/vibeos.sources \
  https://vibeos.top/apt/vibeos.sources
sudo apt update
sudo apt install vibeos libonnxruntime-providers=1.23.2+dfsg-6.1+b1
```

The second name keeps the speech engine's library at the version VibeOS is built with: Debian unstable moved to
ONNX Runtime 1.32 on 23 December 2026, and the archive carries Debian's own 1.23 packages, which apt takes only when
asked by version. Phones already on VibeOS have them.

Navi, Car, OBD2, Podcasts, Getit and Racer are apps from Software, not part of `vibeos`; with apt, name the ones you want
(`sudo apt install vibeos-navi`).

The key's fingerprint is `0802 5010 73FA FEAC CFF5 B808 FF24 1881 81F7 82CB`. The archive's `system` component has
the VibeOS release, the apps from Software among it; `main` has the keyring, third-party apps and VibeOS 0.1.6 for
the phones that still run it. The patched mutter is in its own component, `mutter`, for those who add it.

Or download the `.deb` files from the [latest release](https://github.com/pulpoff/vibeos/releases/latest) into an
empty folder, check them against `SHA256SUMS`, then:

```sh
sha256sum -c SHA256SUMS
sudo apt install ./*.deb
sudo apt-mark hold libmutter-51-0 gir1.2-mutter-51 mutter-common mutter-common-bin
```

The hold keeps the patched mutter from being replaced by Debian's at the next upgrade. Skip the mutter `.deb` files
and the hold if you want Debian's stock mutter. Skip the `vibeos-dictate-*` speech packages you do not need: each
language's model is large.

Then choose **VibeOS** in the session menu at the GDM login screen. To make it the default for automatic login:

```sh
busctl call org.freedesktop.Accounts /org/freedesktop/Accounts/User$(id -u) \
    org.freedesktop.Accounts.User SetSession s vibeos
```

To run without a display manager, see `/usr/share/doc/vibeos-session/README.Debian`.

## Single-zip install images

A single-zip install image puts VibeOS on a whole phone in one step from LineageOS's recovery. One file,
`vibeos-VERSION-DEVICE.zip`, holds both the system and the phone's own part: kernel modules, firmware and the boot
loader. It asks nothing, erases Android and everything on the internal storage, and restarts into VibeOS. LineageOS's
recovery stays on the phone, so you can install again or go back to Android. The current images, 0.2.5 (their
VibeOS packages at 1:0.2.5), are for:

- the Samsung Galaxy S10e (`beyond0lte`), from LineageOS 23 or newer recovery
- the Samsung Galaxy S20 FE, Exynos (`r8s`), from LineageOS 23 or newer recovery
- the POCO X3 NFC (`surya`, `karna`), from LineageOS 22.2-20261102's recovery (its INSTALL text says how), or newer
- the Samsung Galaxy Tab S5e Wi-Fi (`gts4lvwifi`), from LineageOS 22.2 or newer recovery
- the Xiaomi Pad 5 (`nabu`), from TWRP for nabu, started from the computer with `fastboot boot` and never written
  to the tablet: LineageOS's recovery for nabu installs only zips signed with its own build's keys. Its INSTALL text
  says where to get TWRP, and the way back

The S10e and S20 FE zips check the recovery first. In an older one (LineageOS 22.2 has no direct I/O in its `dd`)
they stop and change nothing. The POCO's and the Tab S5e's own recoveries are 22.2: there their zips write through
the page cache and read each part back from the storage.

**To install**, download the zip, `SHA256SUMS` and the phone's `INSTALL-DEVICE.txt` from
[vibeos.top/releases](https://vibeos.top/releases). The INSTALL text says what is erased, what is kept, and the way
back. The phone needs an unlocked bootloader and the LineageOS recovery named above. In recovery, choose Apply update,
then Apply from ADB, and run:

```sh
sha256sum -c SHA256SUMS --ignore-missing
adb sideload vibeos-0.2.5-s10-family.zip
```

**To build one** from a release's system image and device package, on Debian 13 or later:

```sh
cp image/local.conf.example image/local.conf    # set VIBEOS_OUT; rootfs.img goes to $VIBEOS_OUT/system
image/get-update-binary.sh lineage-22.2-20261102-nightly-surya-signed.zip   # LineageOS's updater
make -C image/src s10e-part                     # the partition tool the zip carries
cd image
FULL_DEB=… FULL_BOOT=… FULL_OVERLAY=… FULL_SYSDIVERT=… FULL_ROOTFS=… sh full-device.sh s20 OUT
DEV_DIR=OUT ./build-zips.sh full s20            # -> $VIBEOS_OUT/full/vibeos-VERSION-s20.zip
```

[How to build the one-zip installers](../image/README.md#how-to-build-the-one-zip-installers) in `image/README.md` is
the full how-to. It covers:

- what to install on the build machine;
- where each input comes from;
- the commands for each phone;
- the tests;
- why recovery's memory shapes the zip;
- how to add a device.

## Build from source

```sh
sudo apt build-dep .
dpkg-buildpackage -b -uc -us
```

Each part (`libvibeos`, `libspongy`, `extension`, `session`, `vibeos-launcher`, `apps/*`) is its own
meson project, and `debian/rules` builds them in order.

## Installer images

The installer images on [vibeos.top/releases](https://vibeos.top/releases) (one system zip for every phone, and a
device zip for each phone, both installed from LineageOS's recovery, and the single-zip images above) are made with
the tools in [`image/`](../image/README.md). [`image/nura/`](../image/nura/README.md) makes a device zip for a phone that
[Nura](https://nura.eco) (postmarketOS) has a build for, whichever flavour it runs.

## Not in these packages

- **Device support.** Kernel, firmware, modem and sensor setup, the camera hole's position, and audio routing belong
  in a per-device package. The camera hole is read from libgmobile's display-panel data, or from
  `/etc/gmobile/display-panels/<compatible>.json`.
- **The mobile GNOME Shell** (see [How it is built](#how-it-is-built)). The device images carry it in
  `/opt/gnome-mobile`.
- **Other icon packs and parallax wallpaper sets.** Only VibeOS, gnome-free and the NASA solar system are here.
  VibeOS finds icon packs in `vibeos-launcher/iconpacks` and parallax sets in `vibeos-launcher/parallax`, in
  `~/.local/share` or any system data directory (`/usr/share`), and VibeOS Settings lists both.
