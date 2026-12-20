# Licensing

VibeOS is free and open source software. You can use it, study it, change it and share it, for any purpose,
commercial ones included.

## Which part is under which licence

| Part | Where | Licence | Its text |
|---|---|---|---|
| VibeOS's own code: the session, the home screen, the apps, the system helpers, the SDK, the image and build tools, and everything else not named below | the whole tree | GPL-3.0-or-later | [`LICENSE`](LICENSE) |
| The libraries apps use: libvibeos-1, libvibeos-speech-1, libspongy-1 and libspongy-gtk-1 | [`libvibeos/`](libvibeos), [`speech/`](speech), [`libspongy/`](libspongy) | LGPL-2.1-or-later | `COPYING` in each folder |
| The GNOME Shell extension, as GNOME Shell is GPL | [`extension/`](extension) | GPL-2.0-or-later | [`extension/COPYING`](extension/COPYING) |
| The SDK's app templates, which your own apps start from | [`devtools/vibeos-sdk/templates/`](devtools/vibeos-sdk/templates) | 0BSD | [`templates/LICENSE`](devtools/vibeos-sdk/templates/LICENSE) |
| Patches to other projects' software | [`patches/`](patches/README.md) | the licence of the software each one changes | each folder's README |
| Parts made by others: icons, pictures, sounds, data tables and translations from the Android Open Source Project and LineageOS, Material Symbols, Font Awesome, the fonts, NASA's pictures, OBDex's trouble codes, Piper's voices and the rest | file by file | their own: Apache-2.0, OFL-1.1, CC-BY-4.0, CC0-1.0, public domain and others | [`debian/copyright`](debian/copyright) |

[`debian/copyright`](debian/copyright) lists every file that is not under the licence of the folder it is in.

## What this means for you

- **Using and sharing VibeOS.** Install it on as many devices as you like, sell devices with it, run it in your
  business. If you give VibeOS to others, changed or not, give them its source under the same licences.
- **Making an app.** An app under any licence, open source or closed, can use VibeOS's libraries and ship them in
  its own bundle, a Flatpak for example. The LGPL asks that changes to the libraries themselves stay under the LGPL,
  and that people can put in their own build of a library.
- **Starting from the SDK's template.** The template is 0BSD: the app you make from it is yours, under the licence
  you choose, and you need not keep any notice from the template.

## History

| When | Licence |
|---|---|
| Until 10 December 2026 | Everything under the MIT License ([`LICENSES/MIT.txt`](LICENSES/MIT.txt)). The versions published then stay under it. |
| 10 to 20 December 2026 | The PolyForm Noncommercial License 1.0.0, with an exception that let apps use the libraries; the extension under GPL-2.0-or-later |
| From 20 December 2026 | The licences above |

Everything in this tree, including code first published under the earlier licences, is under the licences above.

## Contributors

Code by others is part of VibeOS, and its authors agreed to these licences:

- **Pascal Garber** ([JumpLink](https://github.com/JumpLink)): 79 commits since 22 November 2026, in the device
  images (`image/`, `image/nura/`), the patches (libcamera, ModemManager and others), the extension, Settings, the
  Camera, the Phone, the home screen and the wake-up helper (`wakeup/`). Those before 10 December 2026 came under the
  MIT License; pull requests #70, #71, #72 and #74 came after.
- **catbomb** ([catbegemot4-dot](https://github.com/catbegemot4-dot)): two commits on 9 December 2026, a parallax
  wallpaper, since taken out of the tree.

New contributions come under the licence of the files they change, and every commit is signed off: see
[CONTRIBUTING.md](CONTRIBUTING.md).
