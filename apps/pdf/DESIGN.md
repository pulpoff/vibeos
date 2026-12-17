# PDF Viewer (vibeos.Pdf): design

A reader for PDFs on the phone, in VibeOS's look (libvibeos), with ideas from MJ PDF (an Android reader,
mudlej.com/projects/mj-pdf, GPL-3.0): its features, not its name, artwork or code.

**Licences.** VibeOS is under the PolyForm Noncommercial License; MJ PDF is GPL-3.0 (and Kotlin): nothing of it is
used. Engines: poppler (GPL) and MuPDF (AGPL) would bind the app to their licences. PDFium (BSD-3-Clause, the engine
MJ PDF and Chrome use) has no Debian package of its own, but it is in Debian on every architecture inside Qt's PDF
module (libqt6pdf6, LGPL-3), which VibeOS links dynamically as it links GTK and VTE (LGPL). So the engine is Qt PDF,
called from one C++ file (src/pdf-engine.cpp) on a worker thread, without a Qt event loop. Cost: ~30 MB of Qt 6
libraries on the phone.

**MJ PDF's features, and what is built here (+) or not (-):**
- + Home: Continue reading, Recent (with covers), the PDFs found in Documents and Downloads; Open (the file chooser,
  which is Files' picker). - Folders tab (Files does it), sort/filter, rename (Files).
- + Reader: continuous scrolling, or page by page sideways (Settings); pinch zoom, double tap to zoom, flings; tap for
  full screen (bars hidden). - Dual pages, crop margins, auto-scroll, rotation lock (later, for tablets).
- + Dark pages (inverted with the hues kept, drawn as a colour matrix: no re-render), sepia, or as the system theme.
- + Search with the results bar (counter, previous, next), hits highlighted; case and accents ignored.
- + Contents (the outline, the current chapter marked, a filter for long ones), bookmarks per file, go to page
  (numbers or the document's own labels), links (inside the file: back returns; web links: asked first).
- + Password-protected files: asked for, never kept; no cover kept for them.
- + Last page and place per file; Text view: the page's text reflowed in the system's font size, selectable
  (copying, and a screen reader's way into the page); Properties.
- + Settings: scrolling, page colours, keep the screen on, remember recent files (off: nothing kept, as incognito).
- - Annotations, highlights, notes, forms, signatures (Qt PDF cannot write PDFs), dictionary/translation, opening web
  URLs, several windows, backup.

**Access.** Every control is a libvibeos pressable or row (Tab, Space, Enter, screen readers). The page view takes the
focus: arrows, Page Up/Down, Space, Home/End, Ctrl+F, F3, Ctrl+L (go to page), Ctrl+plus/minus/0, Ctrl+D (bookmark),
F11; to a screen reader it is a document named by its page ("Page 3 of 12"), described by that page's text, and page
changes are announced.

**Integration.** Package vibeos-pdf (Recommended by the vibeos metapackage), default for application/pdf in the
session's gnome-mimeapps.list, D-Bus activated (Files hands it the file as Open), AppStream metainfo, the icon pack's
"documents" tile. Settings in GSettings vibeos.Pdf; recent files in ~/.local/state/vibeos/pdf; covers in the cache.
