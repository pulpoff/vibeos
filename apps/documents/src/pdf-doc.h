/* PdfDoc: an open document for the app's main thread, its engine (pdf-engine.h) on a thread of its own.
 *
 * The document is loaded there (pdf_doc_load: a status back, and with it what is read once: the pages' sizes and
 * labels, the outline, the metadata), then pages are drawn, their links and text read and searched there, one
 * request at a time, the most urgent first (PdfPriority), each answered on the main loop. A request whose
 * GCancellable is cancelled before its turn is not done, and its callback never runs; one cancelled while it runs is
 * finished but not answered. The thread ends when the document is freed, once every request has been answered.
 *
 * A book (pdf_doc_is_reflowable) is laid out to the reader's page as it loads (pdf_doc_set_reflow first), and again
 * when the page or the text changes (pdf_doc_relayout), before anything asked after it: "layout-changing" is emitted
 * then, with the old pages still there, and "layout-changed" with the new ones (their number, sizes, outline); the
 * requests made for the old pages are not answered (their pages are gone). A place in a book that outlives its
 * layout is a position: its chapter and how far through it (pdf_doc_position).
 *
 * Pages are counted from 0. Sizes are in points (a book's in px). */
#pragma once

#include <gtk/gtk.h>

#include "pdf-engine.h"

G_BEGIN_DECLS

typedef enum {
  PDF_PRIORITY_VISIBLE,          /* a page on the screen */
  PDF_PRIORITY_NEAR,             /* its links and text, the pages next to it */
  PDF_PRIORITY_BACKGROUND,       /* covers, thumbnails */
  PDF_PRIORITY_SEARCH,           /* the search, a page at a time */
} PdfPriority;

#define PDF_TYPE_DOC (pdf_doc_get_type ())
G_DECLARE_FINAL_TYPE (PdfDoc, pdf_doc, PDF, DOC, GObject)

PdfDoc     *pdf_doc_new            (void);

typedef void (*PdfDocLoaded) (PdfDoc *doc, PdfEngineStatus status, gpointer data);
/* opens `path` (with `password`, or NULL); `loaded` runs on the main loop with how it went. A document can be loaded
 * again (asked for a password, then given it) until it has loaded once. */
void        pdf_doc_load           (PdfDoc *self, const char *path, const char *password, PdfDocLoaded loaded,
                                    gpointer data);
gboolean    pdf_doc_is_loaded      (PdfDoc *self);
/* it was opened with a password */
gboolean    pdf_doc_is_locked      (PdfDoc *self);
/* its pages are pictures (a comic book, a TIFF): no text, never shown inverted */
gboolean    pdf_doc_is_pictures    (PdfDoc *self);
const char *pdf_doc_get_path       (PdfDoc *self);
/* a book, laid out to the reader's page */
gboolean    pdf_doc_is_reflowable  (PdfDoc *self);
/* read right to left (pdf_engine_is_right_to_left) */
gboolean    pdf_doc_is_right_to_left (PdfDoc *self);
/* before pdf_doc_load: the page and text a book is laid out to as it loads (the window's, the reader's) */
void        pdf_doc_set_reflow     (PdfDoc *self, const PdfReflow *reflow);
/* a book laid out again to `reflow`: nothing when it is so already, or is about to be */
void        pdf_doc_relayout       (PdfDoc *self, const PdfReflow *reflow);
/* a layout asked for is not back yet */
gboolean    pdf_doc_is_laying_out  (PdfDoc *self);
/* what it was last asked to be laid out to (laid out already, or not yet) */
const PdfReflow *pdf_doc_get_reflow (PdfDoc *self);
/* where (`page`, and `y` down it: 0 to 1) is in the document whatever its layout: its chapter, and how far through
 * it as a share (3.25: a quarter through the fourth chapter); and back */
double      pdf_doc_position       (PdfDoc *self, int page, double y);
void        pdf_doc_find_position  (PdfDoc *self, double position, int *page, double *y);

int         pdf_doc_get_n_pages    (PdfDoc *self);
void        pdf_doc_get_page_size  (PdfDoc *self, int page, double *width, double *height);
/* the widest page's width */
double      pdf_doc_get_max_width  (PdfDoc *self);
/* the page's own label, NULL for its number */
const char *pdf_doc_get_page_label (PdfDoc *self, int page);
/* "iv" or "12" as the user knows it: the label, or the number (from 1) */
char       *pdf_doc_page_name      (PdfDoc *self, int page);
/* the page a name typed by the user is: a number from 1, or one of the labels; -1 for none */
int         pdf_doc_find_page      (PdfDoc *self, const char *name);
GPtrArray  *pdf_doc_get_outline    (PdfDoc *self);          /* of PdfOutlineItem: the document's */
const char *pdf_doc_get_metadata   (PdfDoc *self, PdfMeta field);
GDateTime  *pdf_doc_get_date       (PdfDoc *self, gboolean modified);

/* the part (`x`, `y`, `width` x `height` px) of the page drawn `full_width` x `full_height` px; NULL when it could
 * not be drawn */
typedef void (*PdfDocRendered) (GdkTexture *texture, gpointer data);
void        pdf_doc_render         (PdfDoc *self, int page, int full_width, int full_height, int x, int y,
                                    int width, int height, PdfPriority priority, GCancellable *cancellable,
                                    PdfDocRendered done, gpointer data);

/* the document's cover for the library, `width` px wide: a book's own picture, else its first page */
void        pdf_doc_cover          (PdfDoc *self, int width, PdfDocRendered done, gpointer data);

/* the page's links, read once and kept; NULL until they have been read (pdf_doc_links asks) */
GPtrArray  *pdf_doc_peek_links     (PdfDoc *self, int page);
typedef void (*PdfDocLinks) (PdfDoc *doc, int page, GPtrArray *links, gpointer data);
void        pdf_doc_links          (PdfDoc *self, int page, GCancellable *cancellable, PdfDocLinks done,
                                    gpointer data);

typedef void (*PdfDocText) (PdfDoc *doc, int page, const char *text, gpointer data);
void        pdf_doc_text           (PdfDoc *self, int page, PdfPriority priority, GCancellable *cancellable,
                                    PdfDocText done, gpointer data);

/* what `query` (pdf-search.h's) finds on the page: the rectangles (PdfRect) of each hit, one array a hit */
typedef void (*PdfDocFound) (PdfDoc *doc, int page, GPtrArray *hits, gpointer data);
void        pdf_doc_search         (PdfDoc *self, int page, const char *query, GCancellable *cancellable,
                                    PdfDocFound done, gpointer data);

G_END_DECLS
