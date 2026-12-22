/* pdf-backend: what pdf-engine.c asks of each kind of document it opens, for pdf-engine.c and the backends only.
 *
 *  - pdf-mupdf.c: everything but comic books and TIFF, through MuPDF: PDF (and a PDF compressed with gzip, bzip2 or
 *    xz, read into memory first), XPS, EPUB, FictionBook (FB2, and FBZ: one in a zip), Word, Excel and PowerPoint
 *    (OOXML), Markdown; and what pdf-engine.c makes of the rest: a Kindle book's EPUB files (pdf-mobi.c), plain
 *    text's HTML (pdf-txt.c);
 *  - pdf-comics.c: comic book archives (CBZ, CBR, CB7, CBT), their pictures in name order, through libarchive;
 *  - pdf-tiff.c: TIFF, every page of it, through libtiff.
 *
 * A backend's data belongs to the engine's one thread. The functions marked optional may be NULL: no labels, no
 * metadata, no text, no outline, no links, no layout of its own (its pages are as they are), no cover. */
#pragma once

#include "pdf-engine.h"

#include <gdk-pixbuf/gdk-pixbuf.h>

G_BEGIN_DECLS

typedef struct {
  gboolean pictures;             /* the pages are pictures (photos, scans, drawings): never shown inverted */
  void       (*free)       (gpointer data);
  int        (*n_pages)    (gpointer data);
  void       (*page_size)  (gpointer data, int page, double *width, double *height);
  GBytes    *(*render)     (gpointer data, int page, int full_width, int full_height, int x, int y, int width,
                            int height, gsize *stride);
  char      *(*page_label) (gpointer data, int page);                              /* optional */
  char      *(*metadata)   (gpointer data, PdfMeta field);                         /* optional */
  GDateTime *(*date)       (gpointer data, gboolean modified);                     /* optional */
  gunichar  *(*page_chars) (gpointer data, int page, gsize *length);               /* optional */
  char      *(*page_text)  (gpointer data, int page);                              /* optional */
  GArray    *(*text_rects) (gpointer data, int page, int start, int length);       /* optional */
  GPtrArray *(*outline)    (gpointer data);                                        /* optional */
  GPtrArray *(*links)      (gpointer data, int page);                              /* optional */
  /* a book: laid out to a page and a text of the reader's (its pages then that many, that size) */
  gboolean   (*reflowable) (gpointer data);                                        /* optional */
  int        (*layout)     (gpointer data, const PdfReflow *reflow);               /* optional */
  GArray    *(*chapters)   (gpointer data);                                        /* optional */
  /* the cover's picture file (JPEG, PNG, GIF), from the book's metadata; `path` the file */
  GBytes    *(*cover)      (gpointer data, const char *path);                      /* optional */
  gboolean   (*right_to_left) (gpointer data);                                     /* optional */
} PdfBackend;

/* what pdf-mupdf.c opens: a file, or bytes, or a book's files */
typedef struct {
  const char *path;              /* the file */
  GBytes *bytes;                 /* or what is read instead of it: a PDF uncompressed, a text made HTML, an FB2 */
  GHashTable *files;             /* or a book's files (name -> GBytes): a Kindle book's, as an EPUB's */
  const char *magic;             /* the kind, as MuPDF knows it: "application/pdf", "application/epub+zip" ... */
  GBytes *cover;                 /* what pdf-engine.c found itself: a Kindle book's cover, title and author */
  const char *title, *author;
} PdfSource;

gpointer pdf_mupdf_open  (const PdfSource *source, const char *password, PdfEngineStatus *status);
extern const PdfBackend pdf_mupdf_backend;

gpointer pdf_comics_open (const char *path, PdfEngineStatus *status);
extern const PdfBackend pdf_comics_backend;

gpointer pdf_tiff_open   (const char *path, PdfEngineStatus *status);
extern const PdfBackend pdf_tiff_backend;

/* a part of a picture drawn at FULL_WIDTH x FULL_HEIGHT, on white, as pdf_engine_render () gives it */
GBytes *pdf_picture_render (GdkPixbuf *pixbuf, int full_width, int full_height, int x, int y, int width, int height,
                            gsize *stride);

G_END_DECLS
