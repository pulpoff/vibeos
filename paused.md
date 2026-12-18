# VibeOS: work in progress

State at 2026-12-18 14:15 CET. Before this, the note was written on 2026-12-17 at 22:30, when the new apps were paused; all of them have been resumed since.

Branches named here are local to the development machine unless noted;
`main` and `shell-themes` are on GitHub. Each app branch has a worktree
(`work/<name>` on the development disk), most with a `STATUS.md`.

## Done since the last note

- **1:0.2.4+1, the rotation hotfix:** published to apt at 2026-12-18 08:02. `main` and tag `v0.2.4+1` are pushed. Phones on 0.2.2–0.2.4 turn their screen again.
- **Gallery and Documents are the default apps** (merged into `shell-themes`):
  - GNOME's Image Viewer and Papers are removed by the System update once ours are installed, and they're never in new images.
  - Every picture and document opens in our apps.
- **Tablet window mode** (`tablet-windows` 608a3cf3):
  - all of the reviewer's blocking checks pass on the desk;
  - installed on the Mi Pad 5 for hands-on testing.
- **New apps.** Each is its own package, installable from Software, not in the `vibeos` metapackage. All are installed on the S10e; Info and Notes are also on the Mi Pad, which gets the rest when it next wakes.

| App | Modelled on | Branch | State |
|---|---|---|---|
| **Info** | CPU-Z | `info` ad99e4d9 | done |
| **Notes** (local files only) | Google Keep | `notes` 02f7867c | done; adds pictures through the Gallery's pick mode |
| **OBD2** | Car Scanner | `obd2` 66add0a1 | done; 9,533 trouble codes in English and German from OBDex (CC0) |
| **Getit** (torrents) | Flud | `getit` f9701a12 | done |
| **Podcasts** | AntennaPod | `podcasts` d7bdbe50 | done |
| **Gallery pick mode** | | `gallery-pick` d3ff1a40 | done: `vibeos.Gallery.Picker1`, documented in `docs/developer/app-interfaces.md` |
| **Car** (phone side of car projection) | Android Auto | `car` 8dbe047d | working on the desk against an open-source test head unit (Navi on the car screen, touch, sound both ways); phone build in progress |

- **LibreOffice:** dropped.

## Running now

- **Car:** the arm64 build, then installs on the S10e and the Mi Pad.
- **Device images on 1:0.2.4+1:** the system image and the 5 one-zips (nabu, poco, s10e, s20, s5e). They are reviewed before they replace 0.1.8 on vibeos.top.
- **Tablet window mode:** the hands-on round on the Mi Pad, covering:
  - frame timing;
  - Android apps;
  - the alarm and call screens;
  - a hardware keyboard.

## Finished, waiting for a release (0.2.5)

- `tablet-windows`: tablet window mode.
- `qw-safety`: SSH login and emergency-number safety fixes. Its draft changelog `1:0.2.5` conflicts with 0.2.4+1's at the top.
- `qw-ease`, `qw-ease-launcher`, `qw-ease-words`, `qw-ease-calls`: text size everywhere, answering with two big buttons, plain words, Undo for a removed launcher icon.
- `qw-dev`: the WebKitGTK 2.54.5 security update and its pin, devd test fixes, "VibeOS" in the boot menus, and Vibe tools for text size and Settings pages.
- `licence-line`: the remaining GPL-3 files relicensed to PolyForm, and the libvibeos app exception.
- `launcher-widgets`: home-screen widgets.
- `gallery-pick`: Gallery pick mode. vibeos-sandbox needs a rebuild for sandboxed apps to use it.
- **The new apps:** a store listing for each on vibeos.top.

## Uncommitted in the shell-themes working tree

- **German speech text fixes:** language-switch markers no longer read aloud, and dates and times read properly. Files: `dictate-phonemes.c`, the new `dictate-de-text.c` with its tests, and `dictate-talk.c`.
- `image/build-device.sh` and `image/rootfs/vibeos-device-setup` (GNSS system users), and `image/test/zip-test.sh`.

## Planned

**Voice and speech:**
- Pocket TTS as an optional German voice.
- The wake phrase "Vibe", with a small `vibeos-wake` daemon. "While charging" and "Screen on" come first.
- Reconcile the GigaAM recogniser drafts.
- One Hebrew test clip still gives no text.

**Vibe:**
- Vision help phases 2 and 3.
- Fixed phrases in nl, pl, he and uk.
- The About sheet's jump.

**S10e:**
- Camera: the main camera, packaging the exposure fix, colour, lens shading and white balance.
- Deep sleep: Wi-Fi, the MIF hang, waking by key and modem.
- TV dock: HDMI sound, and sleeping while docked.

**Shell themes:**
- The MIUI shade and control centre.
- One UI looks.

**Persona plan:**
- A VM image.
- Publishing the kernel sources.
- Terminal out of the dock.
- No package list in the store's update check.

**Repo:**
- `zip-test.sh` in `image/test` and `image/nura/test` should run in a private mount namespace.
- libvibeos's CSS gives "Unknown @ rule" with GTK 4.18.

## Decisions waiting for the owner

**New apps:**
- Whether they join the metapackage and the home screen.
- App metainfo says MIT while `debian/copyright` says PolyForm (all apps).

**Notes:**
- Should the pin button show the state or the action?
- Reword the few labels that match Keep's?
- Text formatting, link previews and location reminders later?

**OBD2:**
- Sandbox permissions for serial and Bluetooth adapters, and the `dialout` group.
- Manufacturer data from OBDb is CC BY-SA, so it's left out.

**Getit:**
- RSS, scheduling, VPN-only, proxy and the IP filter.
- A native check of a few de, ru and he terms.

**Podcasts:**
- Should Reset statistics delete the counts?
- A landscape nav rail (needs libvibeos).
- Video episodes are sound only.

**Car:**
- An automatic switch when a car is plugged in. It changes the phone's debug USB gadget, so it's off and manual for now.
- The openh264 patent note.
- The store text.

**Documents:**
- DjVu: its library is GPL.
- Camera videos open in Video, not the Gallery.

**Elsewhere:**
- Launcher widgets: drawn by the launcher, or a D-Bus provider API.
- Small wording and size items from `qw-ease`.
- Vision help: the face as home, auto-shortening, the left key, a dark screen.
- How to merge `shell-themes` with `main`.

## Dropped

- Magic Earth: its SDK can't be licensed for a public package.
- LibreOffice.
- Third-party PR apps stay out of the tree; they can come to Software from their own repos.
