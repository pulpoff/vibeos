/* pdf-engine: one open document, from C, each kind a backend (pdf-backend.h) chosen by the file's first bytes, whatever
 * its name says (but plain text, which has none of its own): MuPDF for PDF, XPS, EPUB, Kindle books (MOBI, AZW, AZW3:
 * made an EPUB's files first, pdf-mobi.c), FictionBook (FB2, FBZ), Word, Excel and PowerPoint (DOCX, XLSX, PPTX),
 * Markdown and plain text (made HTML first, pdf-txt.c); libarchive for comic book archives (CBZ, CBR, CB7, CBT);
 * libtiff for TIFF. A PDF compressed whole with gzip, bzip2 or xz (.pdf.gz and the like) is read into memory and
 * opened as a PDF.
 *
 * A book (EPUB, a Kindle book, FB2, Word, text: MuPDF's HTML engine) has no pages of its own: it is laid out to the
 * reader's page and text (PdfReflow), and again whenever those change; its pages are then all that size. Until it is
 * laid out (pdf_engine_layout) it has one page. Its chapters (an EPUB's files, one for the others) are where a place
 * in it is kept from one layout to another (pdf-doc.h's positions).
 *
 * Everything here is synchronous and belongs to one thread at a time: pdf-doc.c calls it from its worker only. The
 * outline and the links are read at once, and the search is pdf-search.c's over the page's characters.
 *
 * Sizes and places on a page are in points (1/72 inch), from the page's top left corner; a book's in the reader's px;
 * a picture's pixel is a point, unless the file says how many it has to the inch. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct _PdfEngine PdfEngine;

typedef enum {
  PDF_ENGINE_OK,
  PDF_ENGINE_NOT_FOUND,          /* no such file, or it cannot be read */
  PDF_ENGINE_NOT_PDF,            /* not a document of a kind this reads, or a damaged one */
  PDF_ENGINE_PASSWORD,           /* it needs a password: none was given, or not this one */
  PDF_ENGINE_UNSUPPORTED,        /* its encryption is one MuPDF does not know (an archive's, libarchive; a Kindle
                                    book's DRM) */
  PDF_ENGINE_FAILED,             /* anything else */
} PdfEngineStatus;

typedef enum {
  PDF_META_TITLE,
  PDF_META_AUTHOR,
  PDF_META_SUBJECT,
  PDF_META_KEYWORDS,
  PDF_META_CREATOR,              /* the program the document was made in */
  PDF_META_PRODUCER,             /* the one that made the PDF */
} PdfMeta;

typedef struct {
  int level;                     /* 0 for the outline's top items */
  char *title;
  int page;                      /* -1: it goes nowhere */
  double y;                      /* the place on that page it goes to (points from the top; < 0: the page's top) */
} PdfOutlineItem;

typedef struct {
  double x, y, width, height;    /* the link's area on its page */
  int page;                      /* a place in the document: its page, or -1 */
  double dest_y;                 /* and the place on it (points from the top; < 0: the page's top) */
  char *uri;                     /* or a web address (NULL when it is a place in the document) */
} PdfLink;

typedef struct {
  double x, y, width, height;
} PdfRect;

/* the page a book is laid out to, and its text: the page's size in the reader's px, the text's size (1 em) in px, and
 * the reader's own style sheet over the book's (pdf-style.h's: the font, the margins, the line spacing ...) */
typedef struct {
  double width, height;
  double em;
  const char *css;
} PdfReflow;

/* the font families the reader offers for a book's text (those installed are), as Settings offers the system's: the
 * system's font engine gives MuPDF these, and only these */
extern const char *const pdf_reader_fonts[];

/* NULL with *status other than OK; `password` may be NULL */
PdfEngine  *pdf_engine_open         (const char *path, const char *password, PdfEngineStatus *status);
void        pdf_engine_free         (PdfEngine *engine);
gboolean    pdf_engine_is_pictures  (PdfEngine *engine);           /* comics, TIFF: never shown inverted */
/* a book, laid out to the reader's page */
gboolean    pdf_engine_is_reflowable (PdfEngine *engine);
/* read right to left (Hebrew, Arabic): its pages turned the other way, a spread's first on the right */
gboolean    pdf_engine_is_right_to_left (PdfEngine *engine);
/* a book laid out (again) to `reflow`: its pages are then that many, that size; nothing for a document with pages */
void        pdf_engine_layout       (PdfEngine *engine, const PdfReflow *reflow);
/* the first page of each chapter, from 0, ascending (a document with pages: one chapter) */
GArray     *pdf_engine_chapters     (PdfEngine *engine);           /* of int */
/* the book's cover (its metadata's picture: an EPUB's, a Kindle book's, a FictionBook's) drawn `width` px wide, its
 * height in `*height`, as pdf_engine_render () draws a page; NULL where it has none */
GBytes     *pdf_engine_render_cover (PdfEngine *engine, int width, int *height, gsize *stride);

int         pdf_engine_n_pages      (PdfEngine *engine);
void        pdf_engine_page_size    (PdfEngine *engine, int page, double *width, double *height);
/* the page's own label ("iv", "A-3"), or NULL where it is only its number */
char       *pdf_engine_page_label   (PdfEngine *engine, int page);
/* NULL where the document has none */
char       *pdf_engine_metadata     (PdfEngine *engine, PdfMeta field);
/* when it was made (`modified` FALSE) or last changed; NULL where it does not say */
GDateTime  *pdf_engine_date         (PdfEngine *engine, gboolean modified);

/* The page drawn `full_width` x `full_height` px (annotations and form fields included, on white), the part of it
 * from (`x`, `y`) `width` x `height` px: 4 bytes a pixel, B G R A in memory (GDK_MEMORY_B8G8R8A8_PREMULTIPLIED),
 * `*stride` bytes a row. NULL when it cannot be drawn. */
GBytes     *pdf_engine_render       (PdfEngine *engine, int page, int full_width, int full_height,
                                     int x, int y, int width, int height, gsize *stride);

/* the page's characters in their reading order, one per element (NUL-terminated; a character outside the BMP takes
 * two elements, the second 0), with "\r\n" between lines; `*length` elements */
gunichar   *pdf_engine_page_chars   (PdfEngine *engine, int page, gsize *length);
/* the page's text, UTF-8 */
char       *pdf_engine_page_text    (PdfEngine *engine, int page);
/* where characters `start` to `start + length` of pdf_engine_page_chars () are on the page: one rectangle a line */
GArray     *pdf_engine_text_rects   (PdfEngine *engine, int page, int start, int length);   /* of PdfRect */

/* the outline (bookmarks the document came with), depth first */
GPtrArray  *pdf_engine_outline      (PdfEngine *engine);           /* of PdfOutlineItem, freed with the array */
/* the page's links */
GPtrArray  *pdf_engine_links        (PdfEngine *engine, int page); /* of PdfLink, freed with the array */

G_END_DECLS
