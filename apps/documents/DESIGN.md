# Documents (vibeos.Documents): design

A reader for PDFs, comic books and TIFF scans on phones and tablets, in VibeOS's look (libvibeos), with ideas from
MJ PDF (an Android PDF reader, GPL-3.0): its features, not its name, artwork or code. It replaces GNOME's Papers.

**Licences.** Documents is GPL-3.0-or-later, as VibeOS is; MJ PDF is GPL-3.0 (and Kotlin): nothing of it is used.
PDF: poppler (GPL) and MuPDF (AGPL) were ruled out while VibeOS was under the PolyForm Noncommercial License (10 to 20
December 2026). PDFium (BSD-3-Clause) is in Debian on every architecture inside Qt's PDF module (libqt6pdf6, LGPL-3),
linked dynamically as GTK and VTE are, called from one C++ file (src/pdf-qt.cpp) on a worker thread without a Qt
event loop. Cost: ~30 MB of Qt 6 libraries on the phone. Comic books: libarchive (BSD-2-Clause) and gdk-pixbuf; TIFF:
libtiff. DjVu is left out: DjVuLibre, its only library, is GPL-2+, which the earlier licence ruled out; under the GPL
it could be linked (the owner's call).

**Papers' formats** (49.8: PDF, also .pdf.gz/.bz2/.xz and Illustrator; DjVu; CBZ/CBR/CB7/CBT; TIFF): all but DjVu.
The engine (src/pdf-engine.c) picks a backend by the file's first bytes; pictures are never shown inverted, and have
no search or text view.

**MJ PDF's features, and what is built here (+) or not (-):**
- + Library: Continue reading, Recent (covers; a grid when wide), the documents in Documents and Download; Open.
  - Folders tab, sort, rename (Files does them).
- + Reader: continuous or page by page; pinch, double tap, flings; a tap for full screen; two pages side by side on a
  wide window held sideways; the contents docked beside the pages on a tablet held sideways. Rotation or resize keeps
  the page and the place on it. - Crop margins, auto-scroll.
- + Dark pages (a colour matrix keeping hues: no re-render), sepia, or as the system theme.
- + Search (counter, previous, next, hits marked; case and accents ignored), contents with the current chapter, a
  filter for long ones, bookmarks, go to page (numbers or labels), links (back returns; web links asked first).
- + Password-protected files: asked for, never kept, no cover kept. + Last place per file, Text view, Properties.
- + Settings: scrolling, page colours, two pages side by side, keep the screen on, remember recent files.
- - Annotations, forms, signatures (Qt PDF cannot write PDFs), dictionary, several windows.

**Access.** Every control is a libvibeos pressable or row (Tab, Space, Enter, screen readers). The page view takes the
focus: arrows, Page Up/Down, Space, Home/End, Ctrl+F, F3, Ctrl+L, Ctrl+plus/minus/0, Ctrl+D, F11; to a screen reader
it is a document named by its page ("Page 3 of 12"), described by that page's text; page changes are announced.

**Integration.** Package vibeos-documents (Recommended by vibeos; Provides pdf-viewer), the default for Papers' types
but TIFF in session/gnome-mimeapps.list, D-Bus activated, AppStream metainfo, the packs' "documents" icon. The image
removes Papers (image/kit/ourapps-remove) and puts Documents in its home-screen cell; on updated phones the System
update removes it once Documents is in (retire papers), and the launcher moves Papers' cells to Documents.
