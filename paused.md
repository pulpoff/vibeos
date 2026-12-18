# VibeOS: work in progress and paused work

State at 2026-12-17 22:30 CET.

Branches named here are local to the development machine; only `main` and
`shell-themes` are on GitHub. Each paused branch has its own worktree
(`work/<name>` on the development disk) with a `STATUS.md` that says what is
done, what is left and how to resume.

## Running now

| Work | State | Next |
|---|---|---|
| **1:0.2.4+1 rotation hotfix** (ea92b1fa, c06e79b9) | Building all 47 packages | Upgrade checks, then apt and a push of `main` and tag `v0.2.4+1`. No GitHub release page, no site news. |
| **Device images on 1:0.2.4+1** | Waiting for +1 in apt | Rebuild the system image and the 5 one-zips (nabu, poco, s10e, s20, s5e); after review they replace 0.1.8 on vibeos.top. |
| **Tablet window mode** (`tablet-windows`) | Fix round done; the reviewer is rerunning its checks in touch mode | arm64 kit (16 apps, Navi, extension) after the hotfix build, then a Mi Pad 5 test. |

## Paused apps

Each is its own package, installable from Software, not in the `vibeos`
metapackage until decided. Icons are Font Awesome Free glyphs.

| App | Modelled on | Branch | Done | Left |
|---|---|---|---|---|
| **OBD2** | Car Scanner | `obd2` | ~55–60 % | ~3.5–4 h: run the UI against the built-in demo car, screenshots, translate 602 strings |
| **Podcasts** | AntennaPod | `podcasts` (+ `podcasts-add`, `-feeds`, `-lists`, `-player` for the page work) | ~40 % | 6–9 h: the screens (designs written), merge, screenshots, translations |
| **Getit** (torrents) | Flud | `getit` | ~60 % | 6–8 h: rerun the engine and daemon tests, gnome-free icon, Debian package, translations, screenshots |
| **Notes** (local files only) | Google Keep | `notes` | ~55 % | 4–6 h: fix the editor's text layout, remove debug code in `nt-main.c`, screenshots, translations, package |
| **Car** (phone side of car projection) | Android Auto | `car` | Prototype written (~5.7k lines), never compiled cleanly | Days: compile and test, test head unit (OpenAuto, test only), first frame with touch back, then the virtual monitor, USB, wireless, Navi and Vibe in the car, arm64 |

Notes on them:
- **OBD2:** the sandbox's `bluetooth` permission gives radio status only and
  `usb` gives no serial ports, so real adapters work only for unsandboxed
  `vibeos-*` packages.
- **Car:** uses VibeOS's own certificate. Most factory head units accept only
  phones with a Google-issued certificate, so it works with open-source and
  some aftermarket head units and a few factory ones; users will test it. A
  refused certificate gets a plain message, and the connection log can be
  exported without personal data. The research is in `RESEARCH.md`
  (`work/car-research`), with resume steps in its section 10.

## Finished, waiting for a release

- **Info** (like CPU-Z), `info`: done, tests pass; arm64 build and S10e install queued.
- **Gallery** (like Glimpse), `gallery`: on the S10e; replaces Image Viewer.
- **Documents** (PDF viewer), `pdf-viewer`: Qt PDF engine; on the S10e; replaces Papers. Merging conflicts with `gallery` in a few list files (keep both).
- **Launcher widgets**, `launcher-widgets`: on the S10e.
- **Persona-review quick wins:**
  - `qw-safety`: SSH login and emergency-number safety fixes. Its draft changelog `1:0.2.5` conflicts with 0.2.4+1's at the top.
  - `qw-ease`, `qw-ease-launcher`, `qw-ease-words`, `qw-ease-calls`: text size everywhere, answering with two big buttons, plain words, Undo for a removed launcher icon.
  - `qw-dev`: WebKitGTK 2.54.5 security update and its pin, devd test fixes, "VibeOS" in the boot menus, Vibe tools for text size and opening Settings pages.
  - `licence-line`: the remaining GPL-3 files relicensed to PolyForm, the libvibeos app exception.
- **S10e GPS** (`s10e-gnss-s10e3`): published to apt 2026-12-17.

## Uncommitted in the shell-themes working tree

- German speech text fixes, for the update after 0.2.4: language-switch
  markers no longer read aloud, dates and times read properly
  (`dictate-phonemes.c`, new `dictate-de-text.c` with tests, `dictate-talk.c`).
- `image/build-device.sh`, `image/rootfs/vibeos-device-setup` (GNSS system
  users), `image/test/zip-test.sh`.

## Planned

**Next release (0.2.5):**
- Merge `gallery`, `pdf-viewer`, `info`, `launcher-widgets`, `tablet-windows`, the `qw-*` branches and `licence-line`.
- No GNOME default apps on show: Loupe and Papers go, via `ourapps-remove`, the home layout and the mime defaults.

**Voice and speech:**
- Pocket TTS as an optional German voice. It needs a German number normaliser, a new voice type and our own model export.
- The wake phrase ("Vibe"): a small `vibeos-wake` daemon. "While charging" and "Screen on" come first; "Always" waits for a battery measurement.
- Reconcile the two GigaAM recogniser drafts (Russian RNN-T).
- One Hebrew test clip gives no text.

**Vibe:**
- Vision help phases 2 and 3.
- Fixed phrases in nl, pl, he and uk.
- The jumpy About sheet.

**S10e:**
- Camera: the main camera hasn't answered since 12-15 (try a full power-off); package the exposure fix; colour matrices, lens shading and white balance; calibration shots.
- Deep sleep: Wi-Fi surviving it, the MIF module hang, waking by the power key and the modem, sleepd using deep sleep by default.
- TV dock: sound over HDMI, the phone sleeping while docked, isofs in the next kernel configs.

**Shell themes:**
- Test the MIUI shade step 1.
- The MIUI control centre.
- One UI looks for the shade, back gesture and charging.

**Persona plan, agreed:**
- A VM image.
- Publishing the kernel sources.
- Terminal out of the dock.
- No package list in the store's update check.

**Repo:** `image/test/zip-test.sh` and `image/nura/test/zip-test.sh` should run in a private mount namespace (`unshare -m --propagation private`).

**Mi Pad 5:** a PIN tap may be lost when the tablet turns just after waking (unconfirmed).

## Decisions waiting for the owner

- Documents: DjVu support (its library is GPL).
- Launcher widgets: drawn by the launcher, or a D-Bus provider API; plus the open questions in the widgets design.
- Whether the new apps join the metapackage and the home screen.
- Car:
  - an automatic switch when a car is plugged in (it changes the phone's debug USB gadget);
  - the openh264 patent note;
  - the store text.
- OBD2: a sandbox permission for serial and Bluetooth devices.
- App metainfo says MIT while `debian/copyright` says PolyForm (all apps).
- Small wording and size items from `qw-ease`:
  - "My phone" in ru and he;
  - launcher names at text size 2.0;
  - Polish "Oszczędzanie";
  - notifications and the shade footer not following text size;
  - the German download dialog's width.
- Vision help: the face as home, auto-shortening, the left key, a dark screen.
- How to merge `shell-themes` with `main` (conflicts in `dictate-projects-page.c`, `docs/developer/ui.md`, `devd-jobs.c/.h`, `AGENTS.md`).

## Dropped

- Magic Earth: its SDK can't be licensed for a public package.
- Third-party PR apps stay out of the tree; they can come to Software from their own repos.
