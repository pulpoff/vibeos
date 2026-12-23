/* pdf-layout: where a document's pages are in the reader, for a window of a given size.
 *
 * Two ways to read. Continuous: the pages one under the other, fitting the window's width, a small gap between
 * them, scrolled up and down. Page by page: one page (or spread) at a time, fitted whole into the window, the next
 * one beside it, swiped sideways. Either way, on a wide window two pages can stand side by side: a spread, as a
 * book lies open (the first page alone, as its cover, when the document has more than two). A book in Hebrew or
 * Arabic lies the other way round: the next page on the left.
 *
 * Everything is in the reader's px. The zoom (1: fitted) scales the whole layout, gaps and all, so a point of the
 * content at (x, y) is at (x, y) * zoom / old_zoom after a zoom: what the pinch keeps under the fingers.
 *
 * The place (PdfPlace) is where the reader is: the page at the window's top, how far down it the window's top is,
 * and where across it the window's middle is, as shares of the page. It is what survives a rotation or a resize:
 * the layout made again for the new size, the place gives the scroll that shows the same line of the same page at
 * the top. Plain C: no GTK. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  double x, y, width, height;
} PdfBox;

typedef struct {
  int page;                      /* the page at the window's top (from 0) */
  double y;                      /* the window's top, down the page: 0 its top edge, 1 its bottom one */
  double x;                      /* the window's middle, across the page: 0 its left edge, 1 its right one */
} PdfPlace;

typedef struct _PdfLayout PdfLayout;

#define PDF_LAYOUT_GAP 8         /* px between pages, and round them */
#define PDF_LAYOUT_MIN_ZOOM 1.0
#define PDF_LAYOUT_MAX_ZOOM 6.0

PdfLayout *pdf_layout_new          (void);
void       pdf_layout_free         (PdfLayout *self);

/* the pages' sizes in points: `sizes` is n pairs (width, height) */
void       pdf_layout_set_pages    (PdfLayout *self, int n_pages, const double *sizes);
int        pdf_layout_get_n_pages  (PdfLayout *self);
/* page by page (TRUE) or continuous (FALSE, the default) */
void       pdf_layout_set_paged    (PdfLayout *self, gboolean paged);
gboolean   pdf_layout_get_paged    (PdfLayout *self);
/* a book's pages, laid out to the window's size already (pdf-style.h's pdf_style_page): shown at their own size, a
 * point a px, not fitted, and in spreads paired from the first page (TRUE); else fitted (the default) */
void       pdf_layout_set_natural  (PdfLayout *self, gboolean natural);
gboolean   pdf_layout_get_natural  (PdfLayout *self);
/* spreads: two pages side by side (TRUE) or one (the default) */
void       pdf_layout_set_spreads  (PdfLayout *self, gboolean spreads);
gboolean   pdf_layout_get_spreads  (PdfLayout *self);
/* a book read right to left (Hebrew, Arabic): a spread's first page on the right, and page by page the next screen
 * to the left of the one before (TRUE); else left to right (the default) */
void       pdf_layout_set_right_to_left (PdfLayout *self, gboolean rtl);
gboolean   pdf_layout_get_right_to_left (PdfLayout *self);
/* the window: its size, and room kept at its top and bottom (under bars over it) before the first page and after
 * the last when scrolled to the ends */
void       pdf_layout_set_viewport (PdfLayout *self, double width, double height, double top, double bottom);
void       pdf_layout_set_zoom     (PdfLayout *self, double zoom);
double     pdf_layout_get_zoom     (PdfLayout *self);

/* the whole content's size */
void       pdf_layout_get_size     (PdfLayout *self, double *width, double *height);
/* where a page is in the content */
void       pdf_layout_get_box      (PdfLayout *self, int page, PdfBox *box);
/* the row (continuous) or the screen (page by page) a page is in; the pages in one */
int        pdf_layout_get_slot     (PdfLayout *self, int page);
int        pdf_layout_get_n_slots  (PdfLayout *self);
void       pdf_layout_get_slot_pages (PdfLayout *self, int slot, int *first, int *last);
/* page by page: where a screen starts, across */
double     pdf_layout_get_slot_x   (PdfLayout *self, int slot);
/* page by page: the screen a slot is, counted from the left: the slot itself, or right to left the other way round
 * (so it is also the slot a screen is) */
int        pdf_layout_get_screen   (PdfLayout *self, int slot);

/* the scroll brought within the content */
void       pdf_layout_clamp        (PdfLayout *self, double *x, double *y);
/* page by page: the scroll brought within one screen (zoomed in, a screen is wider than the window) */
void       pdf_layout_clamp_to_slot (PdfLayout *self, int slot, double *x, double *y);
/* the first and the last page the window shows scrolled to (x, y); FALSE when it shows none */
gboolean   pdf_layout_get_visible  (PdfLayout *self, double x, double y, int *first, int *last);
/* the page at a point of the content, -1 for none (a gap) */
int        pdf_layout_page_at      (PdfLayout *self, double x, double y);
/* the page the reader is on, scrolled to (x, y): the one across the window's middle (continuous), the screen's
 * first (page by page) */
int        pdf_layout_get_current  (PdfLayout *self, double x, double y);

void       pdf_layout_get_place    (PdfLayout *self, double x, double y, PdfPlace *place);
/* the scroll that shows `place` (clamped) */
void       pdf_layout_scroll_for   (PdfLayout *self, const PdfPlace *place, double *x, double *y);

G_END_DECLS
