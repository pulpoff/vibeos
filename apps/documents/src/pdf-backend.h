/* pdf-backend: what pdf-engine.c asks of each kind of document it opens, for pdf-engine.c and the backends only.
 *
 *  - pdf-qt.cpp: PDF (and a PDF compressed with gzip, bzip2 or xz, read into memory first), through Qt PDF (PDFium);
 *  - pdf-comics.c: comic book archives (CBZ, CBR, CB7, CBT), their pictures in name order, through libarchive;
 *  - pdf-tiff.c: TIFF, every page of it, through libtiff.
 *
 * A backend's data belongs to the engine's one thread. The functions marked optional may be NULL: no labels, no
 * metadata, no text, no outline, no links. */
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
} PdfBackend;

/* PATH, or its contents in BYTES (a PDF that was compressed) */
gpointer pdf_qt_open     (const char *path, GBytes *bytes, const char *password, PdfEngineStatus *status);
extern const PdfBackend pdf_qt_backend;

gpointer pdf_comics_open (const char *path, PdfEngineStatus *status);
extern const PdfBackend pdf_comics_backend;

gpointer pdf_tiff_open   (const char *path, PdfEngineStatus *status);
extern const PdfBackend pdf_tiff_backend;

/* a part of a picture drawn at FULL_WIDTH x FULL_HEIGHT, on white, as pdf_engine_render () gives it */
GBytes *pdf_picture_render (GdkPixbuf *pixbuf, int full_width, int full_height, int x, int y, int width, int height,
                            gsize *stride);

G_END_DECLS
