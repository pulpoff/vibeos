<p align="center"><img src="docs/logo.svg" width="96" alt="VibeOS logo"></p>
<h1 align="center">VibeOS</h1>

<p align="center"><b>Real Linux on your phone, every day.</b><br>
VibeOS turns a used Galaxy, POCO or Xiaomi phone or tablet into a Linux phone you can carry.</p>

<p align="center">
  <a href="https://vibeos.top"><b>Website</b></a> ·
  <a href="#install-in-three-steps"><b>Install</b></a> ·
  <a href="#devices">Devices</a> ·
  <a href="#the-apps">Apps</a> ·
  <a href="https://github.com/pulpoff/vibeos/discussions">Discussions</a> ·
  <a href="https://github.com/pulpoff/vibeos/releases/latest">Latest release</a>
</p>

<p align="center">
  <a href="LICENSING.md"><img alt="Licence: GPL-3.0-or-later" src="https://img.shields.io/badge/licence-GPL--3.0--or--later-blue"></a>
  <a href="https://github.com/pulpoff/vibeos/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/pulpoff/vibeos?label=release"></a>
  <img alt="Debian sid, arm64" src="https://img.shields.io/badge/Debian-sid%20arm64-A81D33?logo=debian">
  <img alt="Ten languages" src="https://img.shields.io/badge/languages-10-green">
</p>

<p align="center">
  <img src="docs/screenshots/lock.png" width="19%" align="top" alt="The lock screen over a solar-system wallpaper">
  <img src="docs/screenshots/messaging.png" width="19%" align="top" alt="Messages: a list of conversations">
  <img src="docs/screenshots/navi.png" width="19%" align="top" alt="Navi: turn right in 110 m, with lanes and a 50 limit">
  <img src="docs/screenshots/weather.png" width="19%" align="top" alt="Weather: partly cloudy in Berlin, hour by hour">
  <img src="docs/screenshots/shade.png" width="19%" align="top" alt="Quick settings and notifications">
</p>

<!-- VIDEO (to come): drag the 60-90 s mp4 into the GitHub editor here; GitHub turns it into a player. The shot
     list is in the owner's open-source staging notes. -->

You can make calls, send texts, take photos, find your way with spoken directions, install apps from a store, and ask
Vibe, an assistant you talk to. Underneath is plain Debian and GNOME on mainline-based kernels, so every GNOME app
runs on it, and updates come through apt. VibeOS is free and open source.

## Will it run on my phone?

| Device | State | Install |
|---|---|---|
| Samsung Galaxy S10e | Daily use: calls, texts, mobile data, camera, GPS, TV out | [Install](https://vibeos.top/releases#s10e) |
| Samsung Galaxy S10 and S10+ (Exynos) | Testing: the S10e's zip installs on them too | [Install](https://vibeos.top/releases#s10) |
| POCO X3 NFC | Daily use: calls, mobile data, camera, GPS, fingerprint | [Install](https://vibeos.top/releases#poco) |
| Samsung Galaxy S20 FE 4G (Exynos) | Daily use: incoming calls, mobile data, GPS. No Bluetooth or cameras yet | [Install](https://vibeos.top/releases#s20-fe) |
| Samsung Galaxy Tab S5e (Wi-Fi) | Daily use, laid out as a tablet. Its zip is still in testing | [Install](https://vibeos.top/releases#tab-s5e) |
| Xiaomi Pad 5 | Daily use, no sleep yet. Its zip is for testers | [Install](https://vibeos.top/releases#xiaomi-pad-5) |
| OnePlus 6T, POCO F1 | Run every day, but there is no zip for them yet | |

What works on each, in detail: [Devices](#devices) below. Your phone isn't listed?
[Ask for it](https://github.com/pulpoff/vibeos/issues/new?template=device-request.yml) or
[vote for it](https://vibeos.top/#potential).

## Install in three steps

1. **Unlock the bootloader** and put LineageOS's recovery on the phone, as you would to install LineageOS. Your
   phone's `INSTALL` text names the version it needs.
2. **Download** your phone's zip, `SHA256SUMS` and `INSTALL-<device>.txt` from
   [vibeos.top/releases](https://vibeos.top/releases#download).
3. **In recovery**, choose **Apply update → Apply from ADB**, and on your computer run
   `adb sideload vibeos-0.2.5-<device>.zip`. About 10 to 20 minutes later the phone starts VibeOS.

> [!WARNING]
> **This erases Android and everything on the phone.** Copy off what you want to keep first. LineageOS's recovery
> stays on the phone, and each `INSTALL` text says how to go back to Android.

The zips install VibeOS 0.2.5; Software's System update then brings 0.3.0, the current release, and later ones.
The Xiaomi Pad 5 installs from TWRP instead of LineageOS's recovery: its `INSTALL` text has the steps. Already
running Debian or Mobian? Add VibeOS's signed apt archive instead: [Install with apt](docs/building.md#install-with-apt).

## Highlights

<table>
<tr>
<td width="33%" valign="top"><img src="docs/screenshots/dialer.png" width="100%" alt="The Phone app's favourites"><br><b>A phone first.</b> Calls and texts come in with the app closed, and alarms wake the phone from sleep.</td>
<td width="33%" valign="top"><img src="docs/screenshots/vibe.png" width="100%" alt="Vibe answering the question &quot;What time is it?&quot;"><br><b>Vibe, an assistant you talk to.</b> Ask it to switch on Wi-Fi, set an alarm, open an app or start a route; it can even use your Android apps for you. Its answers come from a language model on VibeOS's server.</td>
<td width="33%" valign="top"><img src="docs/screenshots/dictate.png" width="100%" alt="Dictate with a paragraph of dictated text"><br><b>Speech that stays on the phone.</b> Dictate turns speech into text on the phone itself, in eight languages, and sends nothing anywhere.</td>
</tr>
<tr>
<td width="33%" valign="top"><img src="docs/screenshots/software.png" width="100%" alt="Software, the app store, with recommended apps"><br><b>An app store with permissions.</b> Apps from Software run in a sandbox and ask before they use the camera, the microphone or your location.</td>
<td width="33%" valign="top"><img src="docs/screenshots/terminal.png" width="100%" alt="The Terminal running ls, tree and uname"><br><b>Real Linux underneath.</b> Plain Debian and GNOME: every GNOME app runs, and a terminal made for touch is one tap away.</td>
<td width="33%" valign="top"><img src="docs/screenshots/recents.png" width="100%" alt="Recents: the Phone and Files side by side"><br><b>Feels like a phone.</b> Swipe up for home and recents, in from the edge for back, down for quick settings.</td>
</tr>
</table>

- **Tablets too.** On a tablet, VibeOS lays out the shell and the apps with two panes, a navigation rail and a
  taskbar.
- **Ten languages.** English, German, Spanish, French, Italian, Dutch, Russian, Polish, Ukrainian and Hebrew: the
  shell, the keyboard and every app.
- **Vision help.** For blind and low-vision users, Vibe becomes one large face: a tap talks, a hold says what is going
  on, and every answer is read out.
- **Android apps, if you need them.** With Waydroid installed, they sit in the app drawer and in Settings → Apps
  like the others, and Vibe can use them for you.

## The apps

VibeOS has 27 apps of its own, written for touch in C and GTK 4. 22 come with it; the five marked *Software* are
there to install when you want them. Navi came with VibeOS up to 0.2.5: a phone that has it keeps it, and System
update keeps it up to date. A phone installed from a 0.2.4 zip gets the Gallery, Documents, Notes and Info with its
first System update; the zips from 0.2.5 on have them already.

**Calls and messages**
- <img src="docs/icons/dialer.png" width="20" height="20" alt=""> **Phone**: favourites, recents, the dialpad, blocked numbers; calls ring with the app closed
- <img src="docs/icons/messaging.png" width="20" height="20" alt=""> **Messages**: SMS conversations, forwarding, archiving, blocked contacts
- <img src="docs/icons/contacts.png" width="20" height="20" alt=""> **Contacts**: your address book, on GNOME's own contact store

**Every day**
- <img src="docs/icons/clock.png" width="20" height="20" alt=""> **Clock**: alarms and timers that wake the phone, world clocks, a stopwatch
- <img src="docs/icons/calendar.png" width="20" height="20" alt=""> **Calendar**: day, month and agenda views, with reminders
- <img src="docs/icons/calculator.png" width="20" height="20" alt=""> **Calculator**: exact arithmetic that keeps every digit, and history
- <img src="docs/icons/weather.png" width="20" height="20" alt=""> **Weather**: the next 24 hours and the week, from Open-Meteo
- <img src="docs/icons/notes.png" width="20" height="20" alt=""> **Notes**: notes, checklists, drawings and voice notes, kept on the phone only
- <img src="docs/icons/compass.png" width="20" height="20" alt=""> **Compass**: the heading and where you are

**Photos, video and reading**
- <img src="docs/icons/camera.png" width="20" height="20" alt=""> **Camera**: photos, videos and barcodes, with flash, timer and grid
- <img src="docs/icons/gallery.png" width="20" height="20" alt=""> **Gallery**: every photo and video by day and by folder
- <img src="docs/icons/video.png" width="20" height="20" alt=""> **Video Player**: Android-style controls, hardware decoding where the phone has it
- <img src="docs/icons/documents.png" width="20" height="20" alt=""> **Documents**: PDFs, comic books and TIFF scans, with search and bookmarks
- <img src="docs/icons/podcasts.png" width="20" height="20" alt=""> **Podcasts** (*Software*): find, subscribe, download and play, with a sleep timer
- <img src="docs/icons/racer.png" width="20" height="20" alt=""> **Racer** (*Software*): an arcade rally across a paper map, by touch, keyboard or game pad

**On the road**
- <img src="docs/icons/navi.png" width="20" height="20" alt=""> **Navi** (*Software*): turn-by-turn directions with lanes, speed limits and spoken prompts
- <img src="docs/icons/car.png" width="20" height="20" alt=""> **Car** (*Software*): the phone on a car's screen, for cars that take phones without Google's certificate
- <img src="docs/icons/obd2.png" width="20" height="20" alt=""> **OBD2** (*Software*): a car's own sensors and trouble codes, through an ELM327 adapter

**Internet and files**
- <img src="docs/icons/browser.png" width="20" height="20" alt=""> **Browser**: a mobile browser on WebKitGTK, with tabs and incognito
- <img src="docs/icons/files.png" width="20" height="20" alt=""> **Files**: your storage, USB drives, the recycle bin, and network shares
- <img src="docs/icons/getit.png" width="20" height="20" alt=""> **Getit** (*Software*): BitTorrent in the background, waiting for Wi-Fi or the charger if you like

**Voice**
- <img src="docs/icons/vibe.png" width="20" height="20" alt=""> **Vibe**: the assistant; open it and speak, or press the power key twice, even on the lock screen
- <img src="docs/icons/dictate.png" width="20" height="20" alt=""> **Dictate**: speech to text on the phone, in eight languages

**The system**
- <img src="docs/icons/settings.png" width="20" height="20" alt=""> **Settings**: Wi-Fi, mobile network, sounds, display, lock screen, apps, language and more, made for touch
- <img src="docs/icons/software.png" width="20" height="20" alt=""> **Software**: the app store, with ratings, reviews and Update all
- <img src="docs/icons/installer.png" width="20" height="20" alt=""> **App Installer**: shows what an install changes before anything does
- <img src="docs/icons/terminal.png" width="20" height="20" alt=""> **Terminal**: a shell with Esc, Tab, Ctrl and the arrows above the keyboard
- <img src="docs/icons/info.png" width="20" height="20" alt=""> **Info**: what the phone is made of and how it is doing, live

<details>
<summary>More screenshots</summary>

<p align="center">
  <img src="docs/screenshots/contacts.png" width="19%" align="top" alt="Contacts">
  <img src="docs/screenshots/browser.png" width="19%" align="top" alt="Browser">
  <img src="docs/screenshots/camera.png" width="19%" align="top" alt="Camera">
  <img src="docs/screenshots/files.png" width="19%" align="top" alt="Files">
  <img src="docs/screenshots/clock.png" width="19%" align="top" alt="Clock">
</p>
<p align="center">
  <img src="docs/screenshots/calendar.png" width="19%" align="top" alt="Calendar">
  <img src="docs/screenshots/calculator.png" width="19%" align="top" alt="Calculator">
  <img src="docs/screenshots/compass.png" width="19%" align="top" alt="Compass">
  <img src="docs/screenshots/settings.png" width="19%" align="top" alt="Settings">
  <img src="docs/screenshots/aod.png" width="19%" align="top" alt="Always-on display">
</p>

These were taken on a Galaxy S10e in November 2026; some apps look a little different now.
</details>

## On a tablet

The same VibeOS on a Xiaomi Pad 5: Settings in two panes, apps in windows you can resize, and a taskbar in Recents.

<table>
<tr>
<td width="50%" valign="top"><img src="docs/screenshots/tablet/home.webp" width="100%" alt="The tablet home screen: a clock, six columns of apps and the dock over the solar-system wallpaper"><br>Home screen</td>
<td width="50%" valign="top"><img src="docs/screenshots/tablet/terminal-window.webp" width="100%" alt="The Terminal as a window over the Browser, showing uname and inxi on the Xiaomi Pad 5"><br>The Terminal in a window, over the Browser</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/screenshots/tablet/two-windows.webp" width="100%" alt="The Calculator and the Terminal as two windows side by side, over the Browser"><br>Two windows side by side</td>
<td width="50%" valign="top"><img src="docs/screenshots/tablet/recents-taskbar.webp" width="100%" alt="Recents: app cards with each app's memory use, over the taskbar with the dock and the open apps"><br>Recents, with the taskbar</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/screenshots/tablet/settings-display.webp" width="100%" alt="Settings: the list of sections on the left and Display on the right"><br>Settings in two panes</td>
<td width="50%" valign="top"><img src="docs/screenshots/tablet/software.webp" width="100%" alt="Software with its navigation rail: new and updated apps, popular apps and popular games"><br>Software, the app store</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="docs/screenshots/tablet/info-soc.webp" width="100%" alt="Info: the Snapdragon 860, its cores, clusters and topology"><br>Info: the Snapdragon 860</td>
<td width="50%" valign="top"><img src="docs/screenshots/tablet/podcasts-player.webp" width="100%" alt="The Podcasts player in landscape: speed, back 10 s, ahead 30 s and the sleep timer"><br>The Podcasts player</td>
</tr>
</table>

## Devices

Tested on our own devices, or as reported by the person who runs it. [vibeos.top](https://vibeos.top/#devices) has
the full list for each, with the kernel it runs.

| Device | Works | Not yet, or known issues |
|---|---|---|
| **Samsung Galaxy S10e** (`beyond0lte`, Exynos) | Calls, texts, mobile data, Wi-Fi, Bluetooth, camera, GPS, sleep, TV out with sound and a game controller | No VoLTE. The deepest sleep is off, and the battery drains faster with the screen off. Bluetooth and Wi-Fi can drop after a long sleep. The fingerprint sensor can't work: the boot loader locks it away from Linux |
| **POCO X3 NFC** (`surya`, `karna`) | Calls, mobile data, Wi-Fi, Bluetooth, camera, GPS, sleep, fingerprint, hardware video decoding | Wi-Fi drops at every sleep and is back about 4 seconds after waking. Restarting can hang on the way down. Texts not confirmed yet |
| **Samsung Galaxy S20 FE 4G** (`r8s`, Exynos) | Incoming calls, mobile data (LTE), Wi-Fi, GPS, sleep, TV out at 1080p, 15 W charging | No Bluetooth or cameras yet; placing a call is untested; asleep, the battery drains about 9 % an hour |
| **Samsung Galaxy Tab S5e Wi-Fi** (`gts4lvwifi`) | Wi-Fi, Bluetooth, camera, sleep, TV out with sound; laid out as a tablet | Sleep can reset it if Bluetooth was turned off first; the cameras have no rear autofocus yet |
| **Xiaomi Pad 5** (`nabu`) | The 120 Hz display, Wi-Fi, four speakers, both cameras, hardware H.264 video | No sleep yet; charging is slow (about 8 W); camera colours not tuned |
| **OnePlus 6T** (`fajita`) | A contributor runs it every day on their own builds: calls with VoLTE, data, Wi-Fi, Bluetooth, cameras, sleep ([its state](image/nura/fajita-mainline.md)) | No zip from us yet |
| **POCO F1** (`beryllium`) | Runs VibeOS every day | Its list and a zip are still to come |

**Any Mobian device:** VibeOS uses the stock services and no device checks, so where Mobian runs well, VibeOS can
too ([install with apt](docs/building.md#install-with-apt)).

## Under the hood

VibeOS is not a shell of its own and doesn't use Phosh. It is a GNOME Shell extension that makes GNOME a touch
system, a home screen drawn with Vulkan or OpenGL ES, a session, the apps above with their own Material 3 widgets,
and a few system helpers, all packaged for Debian. [docs/building.md](docs/building.md) has the details: the
packages, the requirements, installing with apt, the install zips and building from source. App developers start
at [docs/developer](docs/developer/README.md).

## Get help, and help out

- **Questions, ideas, "it works on my phone":** [Discussions](https://github.com/pulpoff/vibeos/discussions).
- **Something broken:** [open an issue](https://github.com/pulpoff/vibeos/issues/new/choose), with your device and
  VibeOS version (Settings → About phone).
- **A security problem:** please report it privately, as [SECURITY.md](SECURITY.md) says.
- **Want to help?** Test it on your phone, translate, report bugs, or bring VibeOS to a new device:
  [CONTRIBUTING.md](CONTRIBUTING.md) starts with ways to help that need no code.

## Licence

VibeOS is free and open source. Its own code is under the **GPL-3.0-or-later**. The libraries apps use (libvibeos,
libvibeos-speech, libspongy) are under the **LGPL-2.1-or-later**, so apps under any licence, closed ones too, can
use them. The GNOME Shell extension is **GPL-2.0-or-later**, as GNOME Shell is, and the SDK's app templates are
**0BSD**. Parts from other projects keep their own licences: icons, images and sounds from AOSP and LineageOS
(Apache-2.0), Roboto and Google Sans Flex (OFL-1.1; "Google Sans Flex" is Google's trademark), NASA's public-domain
pictures, OBDex's trouble codes (CC0) and the rest, file by file in [`debian/copyright`](debian/copyright).
[LICENSING.md](LICENSING.md) says which part is under which licence, and its history.

## Credits

VibeOS is made by [pulpoff](https://github.com/pulpoff), with
**Pascal Garber** ([JumpLink](https://github.com/JumpLink)), who brings VibeOS to the OnePlus 6T and has improved
the device zips, the camera, the modem and much more along the way, and **catbomb**
([catbegemot4-dot](https://github.com/catbegemot4-dot)). Thank you.

It stands on the work of many others: Debian, Mobian and GNOME; the mainline Linux kernel and the people who bring
it to phones, among them chiffathefox (the Exynos 9820 work and U-Boot), the sm7150-mainline and sdm670-mainline
projects, and Kumar-Jy (the Xiaomi Pad 5's kernel); LineageOS and the Android Open Source Project,
whose apps many of VibeOS's are rebuilt from; MapLibre and OpenStreetMap; Moonshine, Vosk and Piper for speech; and
everyone who reports how VibeOS runs on their phone. [patches/README.md](patches/README.md) lists the kernels and
patches each device uses.

<sub>VibeOS, the Linux phone system, is not related to other projects called VibeOS.</sub>
