/* PdfView: a document's pages on the screen, laid out by pdf-layout (continuous or page by page, spreads on a wide
 * window), drawn by the document's worker (pdf-doc) and moved with the fingers, a mouse or the keys.
 *
 * Touch: a finger drags the pages and flings them on; page by page, a swipe goes to the next page (or the one
 * before) and the pages snap. Two fingers pinch the zoom, round the point between them; a double tap zooms in on
 * the point tapped, or back out. A single tap on a link emits "link"; elsewhere "tapped" (the reader shows or hides
 * its bars). A tap while the pages are moving only stops them.
 *
 * Keys (the view takes the focus): the arrows, Page Up and Down, Space and Shift+Space, Home and End; Ctrl and plus,
 * minus or 0 zoom. A mouse wheel scrolls, with Ctrl it zooms.
 *
 * The pages are drawn once at the size they fit (a cache of the pages near the window, by memory), then, zoomed in
 * or on a large screen, the part on the screen again at the screen's full sharpness once the pages stop moving.
 * Dark pages are the pages' colours turned round, white to a dark grey and black to a light one, with every colour
 * keeping its hue; sepia makes white a warm cream.
 *
 * A book (pdf_doc_is_reflowable) is laid out to the view: its page is the room the view has (pdf-style.h), shown at
 * its own size, and its text is the reader's (pdf_view_set_text). When the room changes (a rotation, spreads) or the
 * text does, the book is laid out again, and the view stays on the same words: the place it had, as a position in
 * the book (pdf-doc.h), is found in the new pages; then "relaid-out".
 *
 * For screen readers the view is a document named by its page ("Page 3 of 12"), with that page's text as its
 * description. */
#pragma once

#include <gtk/gtk.h>

#include "pdf-doc.h"
#include "pdf-layout.h"

G_BEGIN_DECLS

typedef enum {
  PDF_COLORS_ORIGINAL,
  PDF_COLORS_DARK,
  PDF_COLORS_SEPIA,
} PdfColors;

#define PDF_TYPE_VIEW (pdf_view_get_type ())
G_DECLARE_FINAL_TYPE (PdfView, pdf_view, PDF, VIEW, GtkWidget)

GtkWidget *pdf_view_new            (void);
/* shows `doc` (loaded) at `place`, or at its start for NULL */
void       pdf_view_set_doc        (PdfView *self, PdfDoc *doc, const PdfPlace *place);
PdfDoc    *pdf_view_get_doc        (PdfView *self);
void       pdf_view_set_paged      (PdfView *self, gboolean paged);
void       pdf_view_set_spreads    (PdfView *self, gboolean spreads);
gboolean   pdf_view_get_spreads    (PdfView *self);
void       pdf_view_set_colors     (PdfView *self, PdfColors colors);
/* a book's text: its size (1 em, px) and the reader's style sheet (pdf-style.h's) */
void       pdf_view_set_text       (PdfView *self, double em, const char *css);
/* room for bars over the view's top and bottom: the first page starts under the top one */
void       pdf_view_set_insets     (PdfView *self, int top, int bottom);

void       pdf_view_get_place      (PdfView *self, PdfPlace *place);
void       pdf_view_set_place      (PdfView *self, const PdfPlace *place);
/* the page the reader is on */
int        pdf_view_get_page       (PdfView *self);
/* to a page, with `y` points from its top at the window's top (-1: the page's top) */
void       pdf_view_go_to          (PdfView *self, int page, double y);
/* a page (or a screen) on, -1 back */
void       pdf_view_step           (PdfView *self, int direction);
double     pdf_view_get_zoom       (PdfView *self);
/* zooms round the window's middle; a factor of 0 goes back to fitting */
void       pdf_view_zoom           (PdfView *self, double factor);

/* the search's hits on a page (each a GArray of PdfRect, in points), shown until cleared; NULL clears the page */
void       pdf_view_set_hits       (PdfView *self, int page, GPtrArray *hits);
void       pdf_view_clear_hits     (PdfView *self);
/* the hit the search is on, drawn stronger and scrolled to (-1: none) */
void       pdf_view_set_current_hit (PdfView *self, int page, int index);

/* for the tests: every page on the screen drawn, at its size, nothing on its way */
gboolean   pdf_view_is_ready       (PdfView *self);

/* Signals: "page-changed" (int page); "settled" (): the pages stopped where the reader left them (the place to keep);
 * "tapped" (): a single tap not on a link; "link" (gpointer PdfLink): a link tapped; "relaid-out" (): a book's new
 * pages shown, at the same place. */

G_END_DECLS
