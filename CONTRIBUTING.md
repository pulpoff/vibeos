# Contributing to VibeOS

Thank you for helping. You don't need to write code to make VibeOS better.

## Ways to help without code

- **Try it on your phone** and tell us what works and what doesn't. A short report in
  [Discussions](https://github.com/pulpoff/vibeos/discussions) or an
  [issue](https://github.com/pulpoff/vibeos/issues/new/choose) helps the next person with the same phone.
- **Ask for your device.** Open a [device request](https://github.com/pulpoff/vibeos/issues/new?template=device-request.yml),
  or vote for it on [vibeos.top](https://vibeos.top/#potential).
- **Report a bug.** Say which device, which VibeOS version (Settings → About phone) and whether you installed from a zip
  or with apt. Steps to see it again are worth more than anything else.
- **Translate.** VibeOS speaks ten languages: English, German, Spanish, French, Italian, Dutch, Russian, Polish,
  Ukrainian and Hebrew. Each app has a `po/` folder, and `tools/i18n/` keeps them in step. A fix to one string is as
  welcome as a new language.
- **Improve the words.** The README, the site's texts and the install guides are read by people who have never
  flashed a phone. If something confused you, say so.

## Ways to help with code

- **Bring VibeOS to a new device.** [How to add a device](image/README.md#7-adding-a-device) and
  [porting the one-zip install](image/README.md#porting-the-one-zip-install-to-another-device) say what it takes.
  [`image/nura/`](image/nura/README.md) makes a device zip for a phone that has a postmarketOS-based build.
- **Fix a bug or build an app.** Each app in `apps/` is its own Meson project; [docs/building.md](docs/building.md)
  says how VibeOS is put together and built, and [docs/developer/](docs/developer/README.md) how apps are made
  with the SDK.
- Before a big change, open an issue or a discussion first, so we can agree on the way.

## How a contribution is licensed

- Your contribution is under the licence of the files it changes, as [LICENSING.md](LICENSING.md) lists:
  - VibeOS's own code: GPL-3.0-or-later;
  - the libraries apps use (`libvibeos/`, `speech/`, `libspongy/`): LGPL-2.1-or-later;
  - the GNOME Shell extension (`extension/`): GPL-2.0-or-later;
  - the SDK's app templates: 0BSD;
  - patches (`patches/`): the licence of the software each one changes.
- You keep your copyright. Nobody gets more rights to your code than you get to everyone else's.
- Send only code you wrote, or code whose licence lets it be used here. Say where it came from: in the commit
  message, in the file's header, and in a `debian/copyright` stanza for the files it is in.
- Copyright lines of others are never removed.

## Sign off every commit

Every commit carries a `Signed-off-by:` line with your name and an e-mail address you can be reached at:

```
Signed-off-by: Your Name <you@example.org>
```

`git commit -s` adds it, and `git rebase --signoff` adds it to the commits of a branch already made. A pull request
whose commits are not all signed off is not merged. A commit by more than one person carries a line for each.

The line says that you certify the [Developer Certificate of Origin 1.1](#developer-certificate-of-origin-11),
below: that you wrote the contribution or have the right to send it, under the licence of the files it changes.

## Security problems

Please don't open a public issue for a security problem: [SECURITY.md](SECURITY.md) says how to report it
privately.

## Developer Certificate of Origin 1.1

```
Developer Certificate of Origin
Version 1.1

Copyright (C) 2004, 2006 The Linux Foundation and its contributors.

Everyone is permitted to copy and distribute verbatim copies of this
license document, but changing it is not allowed.


Developer's Certificate of Origin 1.1

By making a contribution to this project, I certify that:

(a) The contribution was created in whole or in part by me and I
    have the right to submit it under the open source license
    indicated in the file; or

(b) The contribution is based upon previous work that, to the best
    of my knowledge, is covered under an appropriate open source
    license and I have the right under that license to submit that
    work with modifications, whether created in whole or in part
    by me, under the same open source license (unless I am
    permitted to submit under a different license), as indicated
    in the file; or

(c) The contribution was provided directly to me by some other
    person who certified (a), (b) or (c) and I have not modified
    it.

(d) I understand and agree that this project and the contribution
    are public and that a record of the contribution (including all
    personal information I submit with it, including my sign-off) is
    maintained indefinitely and may be redistributed consistent with
    this project or the open source license(s) involved.
```
