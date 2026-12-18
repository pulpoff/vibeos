# Contributing to VibeOS

**Source-available, PolyForm Noncommercial 1.0.0 (MIT before 2026-12-10).**

VibeOS takes contributions: pull requests on [GitHub](https://github.com/pulpoff/vibeos), and issues there. Before
you send code, read how it is licensed, below, and sign off every commit.

## Sign off every commit

Every commit carries a `Signed-off-by:` line with your real name and an e-mail address you can be reached at:

```
Signed-off-by: Your Name <you@example.org>
```

`git commit -s` adds it, and `git rebase --signoff` adds it to the commits of a branch already made. A pull request
whose commits are not all signed off is not merged. A commit by more than one person carries a line for each.

The line says that you certify the [Developer Certificate of Origin 1.1](#developer-certificate-of-origin-11), below:
that you wrote the contribution or have the right to send it, under the licence of the files it changes. The
certificate's text cannot be changed, and it speaks of "the open source license indicated in the file": here that is
the licence the file is under, which for VibeOS's own files is the PolyForm Noncommercial License 1.0.0, not an
open source licence.

## How a contribution is licensed

- **VibeOS's own code** (everything [`debian/copyright`](debian/copyright) puts under PolyForm-Noncommercial-1.0.0):
  your contribution is under the [PolyForm Noncommercial License 1.0.0](LICENSE), as the file is, and in
  `libvibeos/`, `speech/`, `libspongy/` and the SDK's templates with the VibeOS app exception
  ([LICENSE-EXCEPTION](LICENSE-EXCEPTION)) too. By signing off you also grant VibeOS's licensor, pulpoff
  (pashkovsky@gmail.com), a perpetual, worldwide, non-exclusive, royalty-free, irrevocable license to use, copy,
  modify, distribute and sublicense your contribution under any terms, including the commercial licenses of
  [COMMERCIAL.md](COMMERCIAL.md). You keep your copyright, and you may use your own contribution as you like.
- **The GNOME Shell extension** (`extension/`): GPL-2.0-or-later, as GNOME Shell is. **Patches** (`patches/`): the
  licence of the software each one changes. No other grant is made for these, and commercial licenses do not cover
  them.
- **Contributions made before 2026-12-10** were made under the MIT License, and stay under it
  ([LICENSE.MIT](LICENSE.MIT)).

## Code from elsewhere

- Send only code you wrote, or code whose licence lets it be used here. Name where it came from: in the commit
  message, in the file's header, and in a `debian/copyright` stanza for the files it is in.
- Code under the GPL or the LGPL cannot go into a file under the PolyForm license. It can be a separate program under
  its own licence, as the extension and the patches are.
- Copyright lines of others are never removed.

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
