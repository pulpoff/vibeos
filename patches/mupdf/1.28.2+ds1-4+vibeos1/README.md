# MuPDF 1.28.2+ds1-4+vibeos1

The MuPDF library of VibeOS Documents: Debian's `mupdf` 1.28.2+ds1-4 with Debian's own patches, rebuilt without the
fonts Debian builds in and without OCR, and with one fix of ours. It makes two packages, `libmupdf28.2` and
`libmupdf-dev`, which take the place of Debian's of the same names; the rest of Debian's (`mupdf`, `mupdf-tools`,
`python3-mupdf`, `mupdf-doc`) is not built.

| File | What it does |
| --- | --- |
| `debian.diff` | the packaging: `-DTOFU -DTOFU_CJK` (no fonts built in but the 14 standard PDF fonts), no Tesseract or Leptonica, the C library only (no C++ or Python bindings, no viewers or tools, no documentation, so none of their build dependencies), Debian's symbols file less what is left out |
| `vibeos-hyphen-patterns-outside-ascii.patch` | MuPDF reads a hyphenation pattern with a letter outside ASCII whole (it stopped after as many bytes as the pattern has characters), so its own patterns of Russian, Czech, Portuguese and the other languages with such letters break words where they should. Not yet sent to Artifex |

`series` lists the patch. It goes after Debian's own `debian/patches/series`.

## Why

Debian's `libmupdf28.2` is 76 MB installed (arm64), 70 MB of it fonts: Noto for every script, Droid Sans Fallback
and Source Han for Chinese, Japanese and Korean, Charis SIL. It also needs `libtesseract5` and `libleptonica6` (7 MB)
for OCR, which Documents never asks for. VibeOS's phones have the fonts Documents needs as fonts of the system, and
Documents gives MuPDF those through MuPDF's font callbacks (`fz_install_load_system_font_funcs`, in
`apps/documents/src/pdf-mupdf.c`): a PDF's font it does not embed by its name, Chinese, Japanese and Korean by the
character collection, any other letter by its script, from fontconfig. One loss: Debian's had Source Han Serif built
in, the only font with Korean the library had, and the image has no Korean font (Droid Sans Fallback has 3 of the
11,172 Hangul syllables). Korean shows as boxes in Documents as in every other app, until the image has a Korean font
(fonts-baekmuk 28 MB, fonts-noto-cjk 91 MB installed).

The 14 standard PDF fonts (URW's, made from `fonts-urw-base35` at build time, 0.6 MB) stay built in: MuPDF uses them
without asking the application (a form's appearance, XPS, the serif, sans-serif and monospace of a book, and its last
fallback for a symbol, which fails without it), and the system's OpenType copies of URW's Symbol give MuPDF no
characters for a PDF's Greek (Documents' fonts test, `/fonts/standard`, checks this). Leaving them out too
(`-DTOFU_BASE14`) would save that 0.6 MB but needs two changes to MuPDF's source and the system's Type 1 copies.

## Base

Debian source package `mupdf` 1.28.2+ds1-4 (`mupdf_1.28.2+ds1-4.dsc`, sha256
`a8c4f230aaf2a682e23f9edc1b3e0b1794ef3e78ba03f2c87e8107db81126a1a`; `mupdf_1.28.2+ds1.orig.tar.xz` sha256
`6120e29644258845cdde4df7a7ea2cd11dc5a201b1d851891a9305a6bf7ddfed`, `mupdf_1.28.2+ds1-4.debian.tar.xz` sha256
`d93ecc4bc3903be02b0eb4021fd894184e9f08d8094053fe32a175742dacb273`), from Debian sid (`apt-get source`, or
<https://snapshot.debian.org/package/mupdf/1.28.2%2Bds1-4/>).

## Rebuild

On arm64 (Debian sid):

    apt-get source mupdf=1.28.2+ds1-4       # or dget the .dsc from snapshot.debian.org
    cd mupdf-1.28.2+ds1
    patch -p1 < PATCHES/mupdf/1.28.2+ds1-4+vibeos1/debian.diff
    cp PATCHES/mupdf/1.28.2+ds1-4+vibeos1/*.patch debian/patches/
    cat PATCHES/mupdf/1.28.2+ds1-4+vibeos1/series >> debian/patches/series
    dch -v 1.28.2+ds1-4+vibeos1 -D unstable "VibeOS: see patches/mupdf/1.28.2+ds1-4+vibeos1"
    sudo apt-get build-dep ./
    DEB_BUILD_OPTIONS=parallel=6 dpkg-buildpackage -b -uc -us

The build runs Debian's own test (`debian/tests`: a program compiled and linked against the installed headers and
library) unless `nocheck` is given.

### On a Debian update

Debian's security fixes come in its own uploads of `mupdf` (1.28.2+ds1-5, or a 1.28.3). Each is rebuilt the same way:

1. `apt-get source mupdf` (the new version), and the steps above with the new version in `dch -v`: Debian's version
   with `+vibeos1` after it (1.28.2+ds1-5+vibeos1), which apt takes over Debian's.
2. `debian.diff` touches only `debian/control`, `debian/rules`, `debian/clean` and the two `.install` files. If Debian
   changed those and it no longer applies, make the same changes by hand: drop the packages and build dependencies
   other than the library's, add `-DTOFU -DTOFU_CJK` to `CFLAGS`, drop `tesseract=yes ...` from `BUILD_FLAGS`, build
   and install the `shared` / `install-shared-c` targets only, and filter the symbols file in
   `override_dh_makeshlibs`. A new folder here, `patches/mupdf/NEW-VERSION+vibeos1/`, keeps the new diff.
3. If Debian (or Artifex) took the hyphenation fix, drop it from `series`.
4. A new library version (1.29, `libmupdf29`) needs Documents rebuilt against it; `dpkg-gensymbols` stops the build
   if a symbol Documents could use is gone (`override_dh_makeshlibs` removes from Debian's symbols file only
   `libmupdfcpp`'s, the left-out fonts' `_binary_resources_fonts_*` and the OCR's).

Until the rebuild, a phone that updates from Debian gets Debian's newer library, fonts, OCR and all (76 MB and
Tesseract's 7 MB): Documents works with it as well, and the next `+vibeos1` build replaces it. VibeOS's archive pins
none of this, so Debian's security fix is never held back by our build.

## Built

| Package | .deb | Installed | sha256 |
| --- | --- | --- | --- |
| `libmupdf28.2_1.28.2+ds1-4+vibeos1_arm64.deb` | 2.7 MB | 5,950 KB | `95233b6eef3306a20edd811d9dd2f145e13cb01ea396fd873785a77a1dd4ff1d` |
| `libmupdf-dev_1.28.2+ds1-4+vibeos1_arm64.deb` | 184 KB | 907 KB | `111a03086ecc4616b042bc7b9740197180d731c862485f8890b7ac55e4369635` |

Debian's `libmupdf28.2` 1.28.2+ds1-4 for arm64 is a 31.5 MB .deb, 75,981 KB installed, and needs `libtesseract5`
and `libleptonica6` (6.8 MB more installed). The library here is 5.9 MB: its code, the CMaps of Chinese, Japanese and
Korean PDFs, the hyphenation patterns of 48 languages (0.6 MB) and the 14 standard fonts (0.6 MB). It needs
`libjbig2dec0`, `libbrotli1`, `libcmark-gfm*`, `libfreetype6`, `libgumbo4`, `libharfbuzz0b`, `libjpeg62-turbo`,
`libmujs3`, `libopenjp2-7` and `zlib1g`, as Debian's does, but neither Tesseract, Leptonica nor `libstdc++6`.

Built on 2026-12-22 by the steps above, in the desk's arm64 sid chroot under an overlay of its own, its build
dependencies installed by `apt-get build-dep`, with `DEB_BUILD_OPTIONS=parallel=6` (27 minutes under qemu-user).
Debian's build test passed, and `dpkg-gensymbols` found every symbol of Debian's symbols file but those
`override_dh_makeshlibs` removes. Compared with Debian's library, the exported symbols left out are the 654 of the
fonts, the OCR's (`ocr_init`, `ocr_recognise`, `ocr_fin`, Tesseract's and Leptonica's, `fz_set_leptonica_mem` and
`fz_clear_leptonica_mem`), and none other; MuPDF's OCR functions (`fz_new_ocr_device` and the PDF-OCR writer) are
there and fail ("OCR Disabled in this build", "No OCR support in this build"), as in any MuPDF built without it. Documents' tests (`apps/documents`, the
fonts test among them) pass against it on arm64. Not in the archive or an image yet.

## The hyphenation fix upstream

`vibeos-hyphen-patterns-outside-ascii.patch` is ready to go to Artifex (MuPDF's bug tracker,
<https://bugs.ghostscript.com/>, or a pull request on <https://github.com/ArtifexSoftware/mupdf>); it was not sent.
Artifex asks contributors to agree to its contributor licence agreement first. The test: MuPDF's own Russian patterns
broke "достопримечательности" as "досто-при-ме-чат-ельности" and "государственный" as "го-суд-ар-ственный"; with the
fix, "до-сто-при-ме-ча-тель-но-сти" and "го-су-дар-ствен-ный".

## Licence

MuPDF is AGPL-3.0-or-later (Artifex), as is the hyphenation fix. `debian.diff` changes Debian's packaging, which is
GPL-3.0-or-later (`debian/copyright`).
