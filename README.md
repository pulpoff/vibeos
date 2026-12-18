<p align="center"><img src="docs/logo.svg" width="96" alt="VibeOS logo"></p>
<h1 align="center">VibeOS</h1>

**VibeOS is a GNOME-based operating system for touch devices.** It turns GNOME into a system you use with your
fingers: a home screen with pages, a dock and an app drawer, gesture navigation, recents, a status bar, a
notification shade with quick settings, a lock screen with a PIN pad, an always-on display, and its own set of apps
written in GTK 4. Underneath it is plain Debian and GNOME — the same GNOME Shell, mutter, GLib, GTK, systemd,
NetworkManager, ModemManager, PipeWire and evolution-data-server as on a desktop — so every GNOME app runs on it,
and every VibeOS app runs on any Mobian or Debian device with the stock services. It speaks ten languages, English,
German, Spanish, French, Italian, Dutch, Russian, Polish, Ukrainian and Hebrew: the shell, the launcher and every app.

**Source-available, PolyForm Noncommercial 1.0.0 (MIT before 2026-12-10).** Free for private and other noncommercial
use; commercial use needs a license ([License](#license)).

<p align="center">
  <img src="docs/screenshots/home.png" width="19%" align="top" alt="Home screen">
  <img src="docs/screenshots/drawer.png" width="19%" align="top" alt="App drawer">
  <img src="docs/screenshots/shade.png" width="19%" align="top" alt="Quick settings">
  <img src="docs/screenshots/recents.png" width="19%" align="top" alt="Recents">
  <img src="docs/screenshots/lock.png" width="19%" align="top" alt="Lock screen">
</p>

## Where it runs

| Device | Status |
|---|---|
| **Phones** | In daily use: Samsung Galaxy S10e, POCO X3 NFC, Samsung Galaxy S20 FE, OnePlus 6T and POCO F1, on mainline Linux. The S20 FE has no Bluetooth or cameras yet. A contributor runs the 6T every day on their own builds ([its state](image/nura/fajita-mainline.md)); our zip for it, on JumpLink's Linux 7.4, has not been on a 6T yet |
| **Tablets** | In daily use: the Samsung Galaxy Tab S5e, which VibeOS lays out as a tablet (two panes, a navigation rail and a taskbar), and the Xiaomi Pad 5 (no sleep yet; a first installer for testers) |
| **Touch laptops and desktops** | Planned: the same shell and apps, with a docked desktop for keyboard and mouse |
| **Any Mobian device** | VibeOS uses the stock services only, never a device check: where Mobian runs well, VibeOS can |

What works on each device, and its downloads, are on [vibeos.top](https://vibeos.top/#devices).

## The apps

<table>
<tr>
<td width="50%" valign="top"><img src="docs/icons/dialer.png" width="64" height="64" align="left" alt=""><b>Phone</b><br><code>vibeos-dialer</code><br>Calls through ModemManager: favourites, recents, the dialpad, the call log, blocked numbers, the in-call and incoming-call screens; calls ring with the app closed</td>
<td width="50%" valign="top"><img src="docs/icons/messaging.png" width="64" height="64" align="left" alt=""><b>Messages</b><br><code>vibeos-messaging</code><br>SMS through ModemManager: conversations, the composer, forwarding, archiving, blocked contacts; messages are notified with the app closed</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/contacts.png" width="64" height="64" align="left" alt=""><b>Contacts</b><br><code>vibeos-contacts</code><br>The contact list, a contact's details and the editor, on evolution-data-server's address books</td>
<td width="50%" valign="top"><img src="docs/icons/browser.png" width="64" height="64" align="left" alt=""><b>Browser</b><br><code>vibeos-browser</code><br>A mobile browser on WebKitGTK 6: tab grid, bottom toolbar, incognito, home screen shortcuts</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/camera.png" width="64" height="64" align="left" alt=""><b>Camera</b><br><code>vibeos-camera</code><br>Photos, videos and barcode scanning on libcamera and GStreamer, with flash, timer, grid and level</td>
<td width="50%" valign="top"><img src="docs/icons/video.png" width="64" height="64" align="left" alt=""><b>Video Player</b><br><code>vibeos-video</code><br>Videos on mpv under an Android player's controls: a tap shows them, a double tap skips 10 seconds, a slide over the picture sets the volume or the brightness, and where a film was left is remembered; H.264 and HEVC on the device's hardware decoder where it has one, films on a share through GVfs</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/files.png" width="64" height="64" align="left" alt=""><b>Files</b><br><code>vibeos-files</code><br>A file manager on GIO and GVfs: storage, removable media, the recycle bin, recent files, SMB/SFTP/FTP/WebDAV</td>
<td width="50%" valign="top"><img src="docs/icons/clock.png" width="64" height="64" align="left" alt=""><b>Clock</b><br><code>vibeos-clock</code><br>Alarms and timers that ring with the app closed and wake the device from suspend, world clocks, the stopwatch</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/calendar.png" width="64" height="64" align="left" alt=""><b>Calendar</b><br><code>vibeos-calendar</code><br>Day, month and agenda views and the event editor on evolution-data-server; reminders notify with the app closed</td>
<td width="50%" valign="top"><img src="docs/icons/calculator.png" width="64" height="64" align="left" alt=""><b>Calculator</b><br><code>vibeos-calculator</code><br>Exact real arithmetic that keeps every digit you scroll to, history, and the advanced pad</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/weather.png" width="64" height="64" align="left" alt=""><b>Weather</b><br><code>vibeos-weather</code><br>The weather where you are, or in a city you set: the next 24 hours, the week and the details, from Open-Meteo, the place from GeoClue</td>
<td width="50%" valign="top"><img src="docs/icons/compass.png" width="64" height="64" align="left" alt=""><b>Compass</b><br><code>vibeos-compass</code><br>A compass with the heading from iio-sensor-proxy and the position from GeoClue</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/navi.png" width="64" height="64" align="left" alt=""><b>Navi</b><br><code>vibeos-navi</code><br>Turn-by-turn directions for driving on a vector map drawn by MapLibre Native: routes with lanes, speed limits and speed cameras, spoken prompts, search with a microphone, saved places and a reminder to leave; standing, the arrow points by the compass</td>
<td width="50%" valign="top"><img src="docs/icons/dictate.png" width="64" height="64" align="left" alt=""><b>Dictate</b><br><code>vibeos-dictate</code><br>Speech to text on the device itself, with nothing sent anywhere, in English, German, Spanish, French, Italian or Russian</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/vibe.png" width="64" height="64" align="left" alt=""><b>Vibe</b><br><code>vibeos-vibe</code><br>An assistant you talk to (open it and speak, or hold the power key once Settings → System → Gestures → Press &amp; hold power button gives it to Vibe; it opens the power menu otherwise): it answers aloud, turns on the torch and the phone's switches, searches the web and finds a place's opening hours on OpenStreetMap; the answers come from a language model on VibeOS's server</td>
<td width="50%" valign="top"><img src="docs/icons/software.png" width="64" height="64" align="left" alt=""><b>Software</b><br><code>vibeos-software</code><br>The app store, on the VibeOS store at vibeos.top: featured apps, apps and games by category, search, an app's page with screenshots, ratings and reviews, updates and Update all, and a store account to review apps and see them on every device. Installing, updating and uninstalling go through App Installer</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/installer.png" width="64" height="64" align="left" alt=""><b>App Installer</b><br><code>vibeos-installer</code><br>Installs .deb files tapped in Files, and installs and uninstalls apps from the software sources for Software (its D-Bus interface): shows the app, both versions when one is installed, and what else changes, before anything does; PackageKit installs, polkit asks</td>
<td width="50%" valign="top"><img src="docs/icons/settings.png" width="64" height="64" align="left" alt=""><b>Settings</b><br><code>vibeos-settings</code><br>Settings made for touch: Wi-Fi, Bluetooth, mobile network and hotspot, sounds, notifications, display, battery, wallpaper and parallax, the home screen, the lock screen (PIN, pattern, password), location, accounts, apps, language, accessibility. VibeOS opens it wherever GNOME opens a Settings panel</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/terminal.png" width="64" height="64" align="left" alt=""><b>Terminal</b><br><code>vibeos-terminal</code><br>The shell in GNOME's terminal widget (VTE), made for touch: the keyboard comes up over it with a row of Esc, Tab, Ctrl, Alt and the arrows; a long press selects, with handles and Copy and Paste; one finger or two scroll, as a mouse wheel would in less, vim or htop; a pinch zooms the text</td>
<td width="50%" valign="top"><img src="docs/icons/gallery.png" width="64" height="64" align="left" alt=""><b>Gallery</b><br><code>vibeos-gallery</code><br>Every photo and video by day and by folder; full screen, the finger's swipe, pinch and double-tap zoom, Share, Delete with Undo, the camera's details and Set as wallpaper; the default app for pictures</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/documents.png" width="64" height="64" align="left" alt=""><b>Documents</b><br><code>vibeos-documents</code><br>PDFs, comic books (CBZ, CBR, CB7, CBT) and TIFF scans: continuous or page by page, pinch and double-tap zoom, two pages side by side on a wide screen, search, contents, bookmarks, links, password-protected files, dark and sepia pages, and where each file was left; PDF pages drawn by PDFium through Qt's PDF module; the default app for documents</td>
<td width="50%" valign="top"><img src="docs/icons/notes.png" width="64" height="64" align="left" alt=""><b>Notes</b><br><code>vibeos-notes</code><br>Notes, checklists, drawings, photos and voice recordings written down as you speak, as cards in a grid or a list: pinned notes, colours and backgrounds, labels, the archive and the Trash, search by text, colour, label and type, and reminders that notify with the app closed. Kept on the device only</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/info.png" width="64" height="64" align="left" alt=""><b>Info</b><br><code>vibeos-info</code><br>What the device is made of and how it is doing, live: the SoC with each core's clock and the GPU, the device, the system, the battery, every temperature and every sensor, on tabs a swipe apart, and a report of it all to save or share</td>
<td width="50%" valign="top"><img src="docs/icons/obd2.png" width="64" height="64" align="left" alt=""><b>OBD2</b><br><code>vibeos-obd2</code><br>A car's own diagnostics through an ELM327 adapter (Bluetooth, Bluetooth LE, Wi-Fi or USB): the engine's sensors live as a list, charts and a dashboard of gauges; the trouble codes with what they mean (OBDex's 9,533 generic codes, in English and German), and clearing them; the freeze frame, the emission readiness monitors, the VIN and the control units' calibration IDs; fuel used, trips, acceleration times and recordings as CSV; a demo car without an adapter. Installed from Software</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/podcasts.png" width="64" height="64" align="left" alt=""><b>Podcasts</b><br><code>vibeos-podcasts</code><br>Podcasts found on Apple Podcasts, fyyd or gpodder.net with no account, by a feed's address or from OPML: Home, the Queue, the Inbox and Subscriptions, downloads that resume, a player with chapters, speeds and a sleep timer that the shell's media controls and a headset work, and a refresh in the background; installed from Software</td>
<td width="50%" valign="top"><img src="docs/icons/car.png" width="64" height="64" align="left" alt=""><b>Car</b><br><code>vibeos-car</code><br>The phone on a car's screen, for cars that take phones without Google's certificate: Navi, the music playing, calls, messages with short replies and Vibe by voice on the car's touchscreen, knobs and buttons, the phone's sound on the car's speakers with directions over the music, over the car's Wi-Fi once paired by Bluetooth, or by USB (from Software)</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/icons/getit.png" width="64" height="64" align="left" alt=""><b>Getit</b><br><code>vibeos-getit</code><br>BitTorrent on libtorrent: a torrent from a .torrent file, a magnet link or a web address, with the folder and the files wanted; progress, speeds, seeds and peers, and each torrent's files, trackers, peers and pieces; downloads in the background with Pause all in a notification, waiting for Wi-Fi or the charger if asked; torrents made of a file or a folder; installed from Software</td>
<td width="50%" valign="top"></td>
</tr>
</table>

<p align="center">
  <img src="docs/screenshots/dialer.png" width="19%" align="top" alt="Phone">
  <img src="docs/screenshots/messaging.png" width="19%" align="top" alt="Messages">
  <img src="docs/screenshots/contacts.png" width="19%" align="top" alt="Contacts">
  <img src="docs/screenshots/browser.png" width="19%" align="top" alt="Browser">
  <img src="docs/screenshots/camera.png" width="19%" align="top" alt="Camera">
</p>
<p align="center">
  <img src="docs/screenshots/files.png" width="19%" align="top" alt="Files">
  <img src="docs/screenshots/clock.png" width="19%" align="top" alt="Clock">
  <img src="docs/screenshots/calendar.png" width="19%" align="top" alt="Calendar">
  <img src="docs/screenshots/calculator.png" width="19%" align="top" alt="Calculator">
  <img src="docs/screenshots/weather.png" width="19%" align="top" alt="Weather">
</p>
<p align="center">
  <img src="docs/screenshots/compass.png" width="19%" align="top" alt="Compass">
  <img src="docs/screenshots/dictate.png" width="19%" align="top" alt="Dictate">
  <img src="docs/screenshots/settings.png" width="19%" align="top" alt="Settings">
  <img src="docs/screenshots/terminal.png" width="19%" align="top" alt="Terminal">
  <img src="docs/screenshots/software.png" width="19%" align="top" alt="Software">
</p>
<p align="center">
  <img src="docs/screenshots/navi.png" width="19%" align="top" alt="Navi">
  <img src="docs/screenshots/vibe.png" width="19%" align="top" alt="Vibe">
  <img src="docs/screenshots/look.png" width="19%" align="top" alt="Another wallpaper and icon pack">
  <img src="docs/screenshots/wallpaper.png" width="19%" align="top" alt="Parallax wallpaper">
  <img src="docs/screenshots/aod.png" width="19%" align="top" alt="Always-on display">
</p>

## How it is built

VibeOS is not a shell of its own and does not use Phosh. It is:

- **a GNOME Shell extension** (`shell@vibeos`) that replaces the shell's top panel, overview and lock screen with a
  touch device's: gesture navigation (swipe up for home and recents, in from an edge for back), the status bar, the
  shade and quick settings, heads-up notifications, the lock screen and PIN pad, the always-on display, rotation;
- **a session** (`vibeos`) for GDM, or a systemd unit for a device without a display manager;
- **the VibeOS launcher**, the home screen: a Wayland client drawn with Vulkan, or OpenGL ES where the GPU has no
  Vulkan driver, with pages, a dock, an app drawer that follows the finger, widgets, icon packs and icon shapes, and
  tilt-parallax wallpapers;
- **the apps** above, in GTK 4 with their own Material 3 widgets (`libvibeos`, `libspongy`);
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
| `vibeos-navi` | Navi, car navigation with MapLibre Native inside; built on its own by `apps/navi/pkg/build-deb.sh` |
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
`vibeos-dictate-de`, …). The release carries them.

The release also carries **mutter 51.0-3+gp1**: Debian's mutter 51.0-3 with the five patches in
[`patches/mutter`](patches/mutter). A phone needs two of them: one keeps the panel powered for the always-on
display, the other lets a 1080x2280 panel use scale 3. Without them VibeOS still runs, but with no always-on
display and at scale 2.5. All five patches do nothing on a desktop.

[`patches/`](patches/README.md) holds the source changes of every open-source package VibeOS ships in a changed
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

## Install

The simplest way is the signed apt archive at vibeos.top, which also brings every later release:

```sh
sudo curl -fsSLo /usr/share/keyrings/vibeos-archive-keyring.gpg \
  https://vibeos.top/apt/vibeos-archive-keyring.gpg
sudo curl -fsSLo /etc/apt/sources.list.d/vibeos.sources \
  https://vibeos.top/apt/vibeos.sources
sudo apt update
sudo apt install vibeos vibeos-navi
```

The key's fingerprint is `0802 5010 73FA FEAC CFF5 B808 FF24 1881 81F7 82CB`. The archive's `main` has the VibeOS
packages; the patched mutter is in its own component, `mutter`, for those who add it.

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
recovery stays on the phone, so you can install again or go back to Android. The 0.1.8 images are for:

- the Samsung Galaxy S10e (`beyond0lte`), from LineageOS 23 or newer recovery
- the Samsung Galaxy S20 FE, Exynos (`r8s`), from LineageOS 23 or newer recovery
- the POCO X3 NFC (`surya`, `karna`), from LineageOS 22.2-20261102's recovery (its INSTALL text says how), or newer
- the Samsung Galaxy Tab S5e Wi-Fi (`gts4lvwifi`), from LineageOS 22.2 or newer recovery
- the Xiaomi Pad 5 (`nabu`), from LineageOS's recovery in slot a. It writes VibeOS's kernel to slot b and ends in
  fastboot mode: the install is finished only once you run `fastboot set_active b`, then `fastboot reboot`

The S10e and S20 FE zips check the recovery first. In an older one (LineageOS 22.2 has no direct I/O in its `dd`)
they stop and change nothing. The POCO's and the Tab S5e's own recoveries are 22.2, the Xiaomi Pad 5's 22.1: there
their zips write through the page cache and read each part back from the storage.

**To install**, download the zip, `SHA256SUMS` and the phone's `INSTALL-DEVICE.txt` from
[vibeos.top/releases](https://vibeos.top/releases). The INSTALL text says what is erased, what is kept, and the way
back. The phone needs an unlocked bootloader and the LineageOS recovery named above. In recovery, choose Apply update,
then Apply from ADB, and run:

```sh
sha256sum -c SHA256SUMS --ignore-missing
adb sideload vibeos-0.1.8-s10e.zip
```

**To build one** from a release's system image and device package, on Debian 13 or later:

```sh
cp image/local.conf.example image/local.conf    # set VIBEOS_OUT; rootfs.img goes to $VIBEOS_OUT/system
image/get-update-binary.sh lineage-22.2-20261102-nightly-surya-signed.zip   # LineageOS's updater
make -C image/src s10e-part                     # the partition tool the zip carries
cd image
FULL_DEB=… FULL_BOOT=… FULL_OVERLAY=… FULL_SYSDIVERT=… FULL_ROOTFS=… sh full-device.sh s20 OUT
DEV_DIR=OUT ./build-zips.sh full s20            # -> $VIBEOS_OUT/full/vibeos-0.1.8-s20.zip
```

[How to build the one-zip installers](image/README.md#how-to-build-the-one-zip-installers) in `image/README.md` is
the full how-to. It covers:

- what to install on the build machine;
- where each input comes from;
- the commands for each phone;
- the tests;
- why recovery's memory shapes the zip;
- how to add a device.

## Not in these packages

- **Device support.** Kernel, firmware, modem and sensor setup, the camera hole's position, and audio routing belong
  in a per-device package. The camera hole is read from libgmobile's display-panel data, or from
  `/etc/gmobile/display-panels/<compatible>.json`.
- **The mobile GNOME Shell** (see [How it is built](#how-it-is-built)). The device images carry it in
  `/opt/gnome-mobile`.
- **Other icon packs and parallax wallpaper sets.** Only VibeOS, gnome-free and the NASA solar system are here.
  VibeOS finds icon packs in `vibeos-launcher/iconpacks` and parallax sets in `vibeos-launcher/parallax`, in
  `~/.local/share` or any system data directory (`/usr/share`), and VibeOS Settings lists both.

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
the tools in [`image/`](image/README.md). [`image/nura/`](image/nura/README.md) makes a device zip for a phone that
[Nura](https://nura.eco) (postmarketOS) has a build for, whichever flavour it runs.

## License

**Source-available, [PolyForm Noncommercial 1.0.0](LICENSE) (MIT before 2026-12-10).** Free for private users.
Commercial use needs a license.

- **Private and noncommercial use** is free: your own devices, study and hobby projects, charities, schools and public
  bodies ([PolyForm Noncommercial 1.0.0](LICENSE)).
- **Commercial use or deployment**, including shipping VibeOS on devices that are sold, needs a **volume or yearly
  license** and attribution: see [COMMERCIAL.md](COMMERCIAL.md).
- **Apps** under any license, commercial ones included, may use VibeOS's libraries (libvibeos, libvibeos-speech,
  libspongy) and the SDK's templates, and ship those libraries inside their own bundle, a Flatpak for example:
  see [LICENSE-EXCEPTION](LICENSE-EXCEPTION).
- **What was published before 2026-12-10** stays under the [MIT License](LICENSE.MIT).
- **Contributions** are signed off under the Developer Certificate of Origin: see [CONTRIBUTING.md](CONTRIBUTING.md).

OBD2's titles and descriptions of the generic trouble codes, in English and German, are
[OBDex](https://github.com/foerbsnavi/OBDex)'s (commit 9ba1ffa0), dedicated to the public domain under CC0 1.0:
[`apps/obd2/data/codes/README`](apps/obd2/data/codes/README). The GNOME Shell extension (`extension/`) is
GPL-2.0-or-later, as GNOME Shell is. Icons, images and the world-clock table converted from AOSP and LineageOS are
Apache-2.0, as are the Material Symbols glyphs of both icon packs. The solar-system wallpaper's planets, Moon and Sun
are NASA's public-domain images; its README credits each one. The calculator's constructive reals are under the SGI/HP
CRCalc notice, and Roboto and Google Sans Flex are OFL-1.1 ("Google Sans Flex" is Google's trademark:
[`fonts/sansflex/TRADEMARKS.txt`](fonts/sansflex/TRADEMARKS.txt)). [`debian/copyright`](debian/copyright) lists every
file. The patches in [`patches/`](patches/README.md) are under the licences of what they change (the mutter patches
are GPL-2.0-or-later, like mutter); each folder's README names its licence.

