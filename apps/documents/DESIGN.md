# Documents (vibeos.Documents): design

A reader for PDFs, e-books, office documents, plain text, comic books and TIFF scans on phones and tablets, in
VibeOS's look (libvibeos), with ideas from MJ PDF (an Android PDF reader, GPL-3.0): its features, not its name, artwork
or code. It replaces GNOME's Papers. No Qt, no GTK 3, no web view: GTK 4 and libvibeos over MuPDF, a C library.

**Engine: MuPDF** (Artifex, AGPL-3.0-or-later): VibeOS's build of Debian's `mupdf` source package, Debian's source
and patches without the fonts built in and without OCR (libmupdf28.2 1.28.2+ds1-4+vibeos1;
[patches/mupdf/](../../patches/mupdf/) says how it is made and how it is made again on each Debian update, its
security fixes among them). One engine for PDF, XPS, EPUB, FictionBook, MOBI, Word/Excel/PowerPoint
(DOCX, XLSX, PPTX, through its HTML layout), plain text, OpenDocument (made HTML here) and the books' CSS, fonts and
right-to-left text; it replaced
PDFium in Qt's PDF module (0.2.5), which read PDFs alone and brought ~30 MB of Qt 6. Documents stays GPL-3.0-or-later:
GPL-3 section 13 lets it be combined with an AGPL-3 library, the combination then under the AGPL-3's terms as a whole
(its section 13, the source for network users, asks nothing of an app that reads local files); debian/copyright says
so. Comic books: libarchive (BSD-2-Clause) and gdk-pixbuf; TIFF: libtiff; a text file's encoding: uchardet (MPL-1.1).
DjVu is left out: DjVuLibre is GPL-2+ and could be linked now (the owner's call).

**Fonts.** Debian's libmupdf28.2 is 76 MB installed, 70 of it fonts (the Noto, Droid and SIL fallbacks for every
script) and needs Tesseract and Leptonica (OCR, which Documents never asks for: 7 MB). VibeOS's keeps only the 14
standard PDF fonts (URW's, 0.6 MB: MuPDF itself needs them, for forms, XPS and a book's serif, sans-serif and
monospace). src/pdf-mupdf.c gives MuPDF the system's fonts for the rest, by fontconfig: a PDF's font it does not embed,
by its family or PostScript name; Chinese, Japanese and Korean a PDF does not embed, by its character collection
(fonts-droid-fallback on VibeOS); a letter the font in use lacks, by its script, from the font with its letters and
the most symbols (DejaVu Sans for Hebrew, Arabic, Greek, symbols and black-and-white emoji: MuPDF draws no colour
fonts). Korean has no font on the image (Droid Sans Fallback has 3 of its 11,172 syllables; Debian's MuPDF had
Source Han built in), so it shows as boxes, as in every other app; a Korean font is the image's choice (fonts-baekmuk
28 MB, fonts-noto-cjk 91 MB). The 14 standard fonts stay MuPDF's own: the system's OpenType copies of them are the same letters, but MuPDF
reads no characters from their Symbol. tests/test-fonts.c draws a PDF of the 14, Russian, Hebrew and CJK in fonts it
does not embed, a Hebrew book and a text file of seven scripts, and checks that every letter has ink.

**The cost** (arm64, Debian sid, installed): libmupdf28.2 (VibeOS's) 5.8 MB, gumbo (HTML5 parsing, 0.4 MB),
cmark-gfm (Markdown, 0.5 MB), the hyphen packages 4 MB, catdoc (the old .doc and .xls, 0.7 MB): 11.4 MB that 0.2.5 had
not. Qt 6 (libqt6pdf6, -core, -gui, -dbus, -network and what only they needed) goes: 29.9 MB. A phone has 18 MB more
room than with 0.2.5's Documents (with Debian's MuPDF and its OCR, 58 MB less).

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
| ODT, ODS, ODP (and their templates, and flat FODT, FODS, FODP) | src/pdf-odf.c makes HTML of them (GLib's XML parser, libarchive): headings, paragraphs, lists, tables, notes, pictures, bold and italic, alignment; a sheet a table; a slide a page; laid out |
| the old .doc and .xls (Word and Excel 97-2003) | catdoc's catdoc and xls2csv, in a process of their own with a time limit (src/pdf-msole.c): their text, as a text file's (a sheet a table) |
| plain text (.txt, .md, .log, a README) | src/pdf-txt.c makes it HTML: its encoding found, prose as paragraphs, tables, logs and code monospaced |
| CBZ, CBR, CB7, CBT | libarchive, pictures by gdk-pixbuf |
| TIFF | libtiff |

A Kindle book with DRM, an encrypted archive, an OpenDocument drawing or formula and DjVu are not opened: the app says
it cannot open that kind of file. An old .ppt is tried with catdoc's catppt, which reads the slides' text from the
list PowerPoint writes of it: a .ppt LibreOffice wrote has none, and is not opened (the app lists no .ppt as its
own).

**OpenDocument** (src/pdf-odf.c) reads content.xml, styles.xml and meta.xml with GLib's XML parser, as LibreOffice and
the other writers name the parts' elements (office:, text:, table:, draw:, style:). What a page keeps: headings (the
contents), paragraphs, their alignment (centred and to the end over the reader's justified or ragged), indents and page
breaks, bold, italic, underlined, struck, raised and lowered words, sizes relative to the document's own (not a
slide's, not a cell's), numbered and bulleted lists, tables (spans; a sheet's repeated rows and columns, to its
1,048,576th, not spelled out; a number to the right; an empty sheet left out), links, bookmarks, footnotes (at the
end), pictures (PNG, JPEG, GIF, BMP, TIFF, a share of the page's width as of the document's), the language (for
hyphenation), right-to-left paragraphs, the title and author. Left out: fonts and colours (the reader's), headers and
footers, comments, tracked deletions, hidden text, speaker notes, charts and formulas (their pictures are
StarView metafiles MuPDF does not draw). MuPDF 1.28 keeps a block's page-break-after but not its page-break-before,
so a page break is an empty block that ends a page. **The old Office files** (src/pdf-msole.c): Word 97-2003 and
Excel 97-2003 are OLE2 files; which, by the streams named in it, else by its name. catdoc (GPL-2+, 0.7 MB, C) reads
them in a process of its own, stopped after a minute: the reader does not parse them itself. Only their text: no
pictures, no bold, a Word table as lines. Pictures (comics, TIFF) are never shown
inverted, and have no search or text view.

**Books** (the reflowable kinds) are laid out to the view: one page the view's width less the gaps (two pages side by
side on a tablet held sideways, paired from the first: a book's first page is text, not a cover alone), its height
less the bar, which stays in a book's full screen. The Text sheet (the
reader's menu: Text size and font) sets the text's size (12 to 40 px), a font of the system's (the ones Settings offers,
those with the user's language's letters, or the book's own), margins (narrow, normal, wide), line spacing (four
steps), justified or ragged paragraphs and hyphenation (by the book's language; Hebrew is not hyphenated). MuPDF has
TeX's patterns of 48 languages built in, Ukrainian not among them. For the languages VibeOS speaks, Debian's hyphen
packages (LibreOffice's patterns, dependencies: hyphen-de, -es, -fr, -it, -nl, -pl, -ru and -uk, 4 MB installed) take
the place of MuPDF's: src/pdf-mupdf.c reads each in its own character set (ISO-8859-1 and -2, KOI8-R and -U, UTF-8),
takes the last level of a file with two (German's and French's first is LibreOffice's compound-word level, which
MuPDF has no use for), and puts them into MuPDF's tree at the book's first layout (not for a cover in the library).
MuPDF 1.28 read a pattern with a letter outside ASCII only in part, so its own Russian, Czech or Portuguese broke words
in the wrong places; VibeOS's MuPDF has the fix (patches/mupdf/, not yet sent to Artifex). The Text sheet's settings
are a style sheet (src/pdf-style.c) over the book's own, kept in GSettings for every book. A change, a rotation or a resize lays the book out again on the
worker thread; the place is kept as a position (the chapter and the share of it read), not a page: the same words stay
at the top. Bookmarks and the last place of a book are positions too. A small change of height (full screen, the status
bar) does not lay it out again. The library shows a book's own cover (EPUB, FictionBook, Kindle).

**Right to left.** A PDF that says it is read right to left (its viewer preferences' Direction R2L), and a book whose
first pages' letters are mostly Hebrew, Arabic or another script written so, have two pages side by side with the
first on the right; a swipe to the right, and the left arrow, turn to the next page. A book's paragraphs are then laid
out right to left (src/pdf-mupdf.c, `@page{direction:rtl}`): MuPDF takes a book's as left to right unless its markup
says otherwise, which few books do, and put their headings and their paragraphs' last lines on the left.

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
