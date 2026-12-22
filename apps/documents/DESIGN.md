# Documents (vibeos.Documents): design

A reader for PDFs, e-books, office documents, plain text, comic books and TIFF scans on phones and tablets, in
VibeOS's look (libvibeos), with ideas from MJ PDF (an Android PDF reader, GPL-3.0): its features, not its name, artwork
or code. It replaces GNOME's Papers. No Qt, no GTK 3, no web view: GTK 4 and libvibeos over MuPDF, a C library.

**Engine: MuPDF** (Artifex, AGPL-3.0-or-later; Debian's libmupdf, a shared library since 1.24, so its security fixes
come with Debian's updates, not with ours). One engine for PDF, XPS, EPUB, FictionBook, MOBI, Word/Excel/PowerPoint
(DOCX, XLSX, PPTX, through its HTML layout), plain text and the books' CSS, fonts and right-to-left text; it replaced
PDFium in Qt's PDF module (0.2.5), which read PDFs alone and brought ~30 MB of Qt 6. Documents stays GPL-3.0-or-later:
GPL-3 section 13 lets it be combined with an AGPL-3 library, the combination then under the AGPL-3's terms as a whole
(its section 13, the source for network users, asks nothing of an app that reads local files); debian/copyright says
so. Comic books: libarchive (BSD-2-Clause) and gdk-pixbuf; TIFF: libtiff; a text file's encoding: uchardet (MPL-1.1).
DjVu is left out: DjVuLibre is GPL-2+ and could be linked now (the owner's call).

**The cost** (arm64, Debian sid, installed): libmupdf28.2 76 MB (its fonts built in: the Noto and Droid fallbacks for
every script, CJK included), and what of it the image lacks: tesseract and leptonica (OCR, which Documents never asks
for: 7 MB), gumbo (HTML5 parsing, 0.5 MB), cmark-gfm (Markdown, 0.6 MB). Qt 6 (libqt6pdf6, -core, -gui and what only
they needed) goes: ~30 MB. A MuPDF of our own (no OCR, no CJK fonts, which the system's Noto CJK covers) would be
much smaller, but would be ours to keep secure; Debian's is used until the owner wants that.

**Formats** (src/pdf-engine.c picks by the first bytes, then the name):

| kind | how |
| --- | --- |
| PDF, .pdf.gz/.bz2/.xz, Illustrator | MuPDF; fixed pages |
| XPS, OpenXPS | MuPDF; fixed pages |
| EPUB 2 and 3 | MuPDF; laid out to the screen |
| FictionBook (.fb2, .fbz / .fb2.zip) | MuPDF (the .fb2 out of its zip first); laid out |
| MOBI 6 (.mobi, .prc, .azw) | src/pdf-mobi.c makes it an EPUB's files (MuPDF's own MOBI reader drops the contents and the links, and cannot read HUFF/CDIC-compressed books); laid out |
| KF8 (.azw3, and the KF8 half of a .mobi with both) | src/pdf-mobi.c (MuPDF has no KF8: it read the old half or nothing) |
| DOCX, XLSX, PPTX | MuPDF's office reader (text and tables, simple pictures; not a word processor's layout) |
| plain text (.txt, .md, .log, a README) | src/pdf-txt.c makes it HTML: its encoding found, prose as paragraphs, tables, logs and code monospaced |
| CBZ, CBR, CB7, CBT | libarchive, pictures by gdk-pixbuf |
| TIFF | libtiff |

A Kindle book with DRM, an encrypted archive, ODT/ODS/ODP (MuPDF has no reader for them) and the old binary .doc,
.xls, .ppt are not opened: the app says it cannot open that kind of file. Pictures (comics, TIFF) are never shown
inverted, and have no search or text view.

**Books** (the reflowable kinds) are laid out to the view: one page the view's width less the gaps (two pages side by
side on a tablet held sideways, paired from the first: a book's first page is text, not a cover alone), its height
less the bar, which stays in a book's full screen. The Text sheet (the
reader's menu: Text size and font) sets the text's size (12 to 40 px), a font of the system's (the ones Settings offers,
those with the user's language's letters, or the book's own), margins (narrow, normal, wide), line spacing (four
steps), justified or ragged paragraphs and hyphenation (by the book's language, from the TeX patterns built into MuPDF:
48 languages, Russian, German, Polish and the other European ones among them; Ukrainian, which MuPDF lacks, from
hyphen-uk, LibreOffice's patterns, a dependency of 0.4 MB; Hebrew is not hyphenated. MuPDF 1.28 reads a pattern with
a letter outside ASCII wrongly, so its Russian, and its other languages' patterns with such letters, break words in
the wrong places; src/pdf-mupdf.c puts a hyphen package's patterns into MuPDF's tree itself, and they take the place
of MuPDF's for Ukrainian and for the user's languages whose hyphen package is installed): a style sheet (src/pdf-style.c) over
the book's own, kept in GSettings for every book. A change, a rotation or a resize lays the book out again on the
worker thread; the place is kept as a position (the chapter and the share of it read), not a page: the same words stay
at the top. Bookmarks and the last place of a book are positions too. A small change of height (full screen, the status
bar) does not lay it out again. The library shows a book's own cover (EPUB, FictionBook, Kindle).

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
- - Annotations, forms, signatures (MuPDF could write them: not built), dictionary, several windows.

**Access.** Every control is a libvibeos pressable or row (Tab, Space, Enter, screen readers). The page view takes the
focus: arrows, Page Up/Down, Space, Home/End, Ctrl+F, F3, Ctrl+L, Ctrl+plus/minus/0, Ctrl+D, F11; to a screen reader
it is a document named by its page ("Page 3 of 12"), described by that page's text; page changes are announced.

**Integration.** Package vibeos-documents (Recommended by vibeos; Provides pdf-viewer), the default for Papers' types
but TIFF, and for XPS and the e-books, in session/gnome-mimeapps.list; it also opens Word, Excel, PowerPoint and plain
text files, whose default stays an editor's where one is installed. D-Bus activated, AppStream metainfo, the packs'
"documents" icon. The image removes Papers (image/kit/ourapps-remove) and puts Documents in its home-screen cell; on
updated phones the System update removes it once Documents is in (retire papers), and the launcher moves Papers' cells
to Documents.
